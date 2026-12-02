#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "utils.h"

#include "Program.h"
#include "GuestMemory.h"
#include "IoPortBus.h"
#include "VgaDevice.h"
#include "VgaWindow.h"
#include "X86Decoder.h"

#include <windows.h>
#include <mmsystem.h>
#include <winhvplatform.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <iostream>
#include <system_error>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "WinHvPlatform.lib")

namespace {
	constexpr uint64
		LowRamBase = 0x00000000,
		LowRamSize = 0x000A0000,
		ReservedLowBase = 0x000C0000,
		ReservedLowSize = 0x00020000,
		ExtendedRamBase = 0x00100000,
		ExtendedRamSize = 32ULL * 1024 * 1024,
		VgaRomBase = 0x000C0000,
		A20WindowSize = 0x10000
	;

	constexpr WHV_MAP_GPA_RANGE_FLAGS MapFlagsReadWriteExecute = WHvMapGpaRangeFlagRead | WHvMapGpaRangeFlagWrite | WHvMapGpaRangeFlagExecute;

	WHV_REGISTER_VALUE MakeRegister(uint64 value) {
		WHV_REGISTER_VALUE r{};
		r.Reg64 = value;
		return r;
	}

	WHV_REGISTER_VALUE MakeSegment(uint64 base, uint32 limit, uint16 selector, uint16 attributes) {
		WHV_REGISTER_VALUE r{};
		r.Segment.Base = base;
		r.Segment.Limit = limit;
		r.Segment.Selector = selector;
		r.Segment.Attributes = attributes;
		return r;
	}

	WHV_REGISTER_VALUE DataSegment() { return MakeSegment(0, 0xFFFF, 0, 0x0093); }
	WHV_REGISTER_VALUE ResetCodeSegment() { return MakeSegment(0xFFFF0000ULL, 0xFFFF, 0xF000, 0x009B); }

	std::unique_ptr<GuestMemory> lowRam;
	std::unique_ptr<GuestMemory> reservedLowMemory;
	std::unique_ptr<GuestMemory> extendedRam;
	std::unique_ptr<GuestMemory> biosLowMemory;
	std::unique_ptr<GuestMemory> biosHighMemory;
	void* lowHost = nullptr;
	void* hmaHost = nullptr;
	bool a20Enabled = true;
	std::vector<GuestMemory*> guestRegions;
	std::vector<uint8> biosImage;
	std::vector<uint8> vgaRomImage;
	
	std::unique_ptr<IoPortBus> ioBus;

	WHV_PARTITION_HANDLE activePartition = nullptr;
	std::atomic<bool> processorCreated { false };
	std::atomic<bool> cpuResetRequested { false };
	std::atomic<bool> kickRunning { false };
	std::once_flag disposeOnceFlag;
	std::mutex disposeMutex;


	int lastTranslate = 0;

	std::string FormatString(const char* format, ...) {
		char buffer[1024];
		va_list args;
		va_start(args, format);
		std::vsnprintf(buffer, sizeof(buffer), format, args);
		va_end(args);
		return buffer;
	}

	unsigned long long U(uint64 v) { return static_cast<unsigned long long>(v); }

	void Check(HRESULT result, const std::string& operation) {
		if (result < 0)
			throw std::runtime_error(operation + " failed. HRESULT: 0x" + FormatString("%08X", static_cast<unsigned>(result)));
	}

	std::string FindFile(const std::string& name) {
		namespace fs = std::filesystem;
		char exePath[MAX_PATH] = {};
		GetModuleFileNameA(nullptr, exePath, MAX_PATH);
		fs::path baseDir = fs::path(exePath).parent_path();

		std::error_code ec;
		fs::path candidates[] = {
			fs::current_path(ec) / "Files" / name, baseDir / "Files" / name, baseDir / name};

		for (const auto& candidate : candidates)
			if (fs::exists(candidate, ec))
				return candidate.string();
		
		return {};
	}

	std::vector<uint8> ReadFile(const std::string& path) {
		std::ifstream f(path, std::ios::binary | std::ios::ate);
		if (!f)
			throw std::runtime_error("Cannot open file: " + path);

		std::streamsize size = f.tellg();
		f.seekg(0, std::ios::beg);
		std::vector<uint8> data(static_cast<size_t>(size));
		if (size > 0)
			f.read(reinterpret_cast<char*>(data.data()), size);

		return data;
	}

	std::vector<uint8> LoadBios() {
		std::string path = FindFile("bios.bin");
		if (path.empty())
			throw std::runtime_error("BIOS file not found. (Files\\bios.bin)");

		std::vector<uint8> file = ReadFile(path);
		size_t n = file.size();
		if (n != 0x10000 && n != 0x20000 && n != 0x40000 && n != 0x80000)
			throw std::runtime_error(FormatString("BIOS has %zu bytes. (expected 64, 128, 256, 512 KB)", n));

		return file;
	}

	void SetRegisters(WHV_PARTITION_HANDLE partition, std::initializer_list<WHV_REGISTER_NAME> names,
		std::initializer_list<WHV_REGISTER_VALUE> values) {
		std::vector<WHV_REGISTER_NAME> n(names);
		std::vector<WHV_REGISTER_VALUE> v(values);
		Check(WHvSetVirtualProcessorRegisters(partition, 0, n.data(), static_cast<UINT32>(n.size()), v.data()), "WHvSetVirtualProcessorRegisters");
	}

	void SetRegistersV(WHV_PARTITION_HANDLE partition, const std::vector<WHV_REGISTER_NAME>& names,
		const std::vector<WHV_REGISTER_VALUE>& values) {
		Check(WHvSetVirtualProcessorRegisters(partition, 0, names.data(), static_cast<UINT32>(names.size()), values.data()), "WHvSetVirtualProcessorRegisters");
	}

	HRESULT GetRegisters(WHV_PARTITION_HANDLE partition, const std::vector<WHV_REGISTER_NAME>& names,
		std::vector<WHV_REGISTER_VALUE>& out) {
		out.assign(names.size(), MakeRegister(0));
		return WHvGetVirtualProcessorRegisters(partition, 0, names.data(), static_cast<UINT32>(names.size()), out.data());
	}

	uint64 GetRegister(WHV_PARTITION_HANDLE partition, WHV_REGISTER_NAME registerName) {
		WHV_REGISTER_VALUE value = MakeRegister(0);
		Check(WHvGetVirtualProcessorRegisters(partition, 0, &registerName, 1, &value), "WHvGetVirtualProcessorRegisters");
		return value.Reg64;
	}

	void SetGeneralRegister(WHV_PARTITION_HANDLE partition, WHV_REGISTER_NAME registerName, uint64 value, int operandSize) {
		if (operandSize == 8) {
			uint64 previous = GetRegister(partition, registerName);
			value = (previous & ~0xFFULL) | (value & 0xFFULL);
		}
		else if (operandSize == 16) {
			uint64 previous = GetRegister(partition, registerName);
			value = (previous & 0xFFFFFFFFFFFF0000ULL) | (value & 0xFFFFULL);
		}
		else if (operandSize == 32) {
			value &= 0xFFFFFFFFULL;
		}

		SetRegisters(partition, { registerName }, { MakeRegister(value) });
	}

	void SetByteRegister(WHV_PARTITION_HANDLE partition, int index, uint8 value) {
		if (index < 4) {
			SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(index), value, 8);
			return;
		}

		auto baseReg = static_cast<WHV_REGISTER_NAME>(index - 4);
		uint64 previous = GetRegister(partition, baseReg);
		SetRegisters(partition, { baseReg }, { MakeRegister((previous & ~0xFF00ULL) | (static_cast<uint64>(value) << 8)) });
	}

	void InitResetState(WHV_PARTITION_HANDLE partition) {
		SetRegisters(partition, { WHvX64RegisterCs, WHvX64RegisterRip, WHvX64RegisterRflags }, { ResetCodeSegment(), MakeRegister(0xFFF0), MakeRegister(0x2) });
	}

	void ResetVcpu(WHV_PARTITION_HANDLE partition) {
		std::vector<WHV_REGISTER_NAME> names = {
			WHvX64RegisterRax, WHvX64RegisterRcx, WHvX64RegisterRdx, WHvX64RegisterRbx,
			WHvX64RegisterRsp, WHvX64RegisterRbp, WHvX64RegisterRsi, WHvX64RegisterRdi,
			WHvX64RegisterCr0, WHvX64RegisterCr4, WHvX64RegisterCr3, WHvX64RegisterEs,
			WHvX64RegisterCs, WHvX64RegisterSs, WHvX64RegisterDs, WHvX64RegisterFs,
			WHvX64RegisterGs, WHvX64RegisterRip, WHvX64RegisterRflags, WHvRegisterPendingInterruption
		};

		std::vector<WHV_REGISTER_VALUE> values(names.size(), MakeRegister(0));
		values[11] = DataSegment();
		values[12] = ResetCodeSegment();
		values[13] = DataSegment();
		values[14] = DataSegment();
		values[15] = DataSegment();
		values[16] = DataSegment();
		values[17] = MakeRegister(0xFFF0);
		values[18] = MakeRegister(0x2);
		values[19] = MakeRegister(0);

		SetRegistersV(partition, names, values);
	}

	void TryInterrupt(WHV_PARTITION_HANDLE partition) {
		std::vector<WHV_REGISTER_VALUE> state;
		if (GetRegisters(partition, { WHvX64RegisterRflags, WHvRegisterPendingInterruption, WHvRegisterInterruptState }, state) < 0)
			return;

		bool flag = (state[0].Reg64 & 0x200) != 0;
		bool event = (state[1].Reg64 & 0x1) != 0;
		bool shadow = (state[2].Reg64 & 0x1) != 0;

		uint8 vector = 0;
		if (flag && !event && !shadow && ioBus->GetPendingInterrupt(vector)) {
			SetRegisters(partition, { WHvRegisterPendingInterruption }, { MakeRegister(0x1ULL | (static_cast<uint64>(vector) << 16)) });
			return;
		}

		WHV_REGISTER_VALUE notify = MakeRegister(0x2);
		WHV_REGISTER_NAME name = WHvRegisterDeliverabilityNotifications;
		WHvSetVirtualProcessorRegisters(partition, 0, &name, 1, &notify);
	}

	std::thread kickThread;

	void StartKickThread(WHV_PARTITION_HANDLE partition) {
		kickRunning = true;
		kickThread = std::thread([partition]() {
			while (kickRunning.load()) {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				if (kickRunning.load() && partition != nullptr)
					WHvCancelRunVirtualProcessor(partition, 0, 0);
			}
		});
	}

	void* AllocatePages(uint64 size) {
		void* memory = VirtualAlloc(nullptr, static_cast<SIZE_T>(size), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
		if (memory == nullptr)
			throw std::bad_alloc();

		return memory;
	}

	void SetA20(WHV_PARTITION_HANDLE partition, bool enabled) {
		if (partition == nullptr || a20Enabled == enabled)
			return;

		Check(WHvUnmapGpaRange(partition, ExtendedRamBase, A20WindowSize), "WHvUnmapGpaRange (A20)");
		Check(WHvMapGpaRange(partition, enabled ? hmaHost : lowHost, ExtendedRamBase, A20WindowSize, MapFlagsReadWriteExecute), "WHvMapGpaRange (A20)");
		a20Enabled = enabled;
	}

	bool GetHostAddress(uint64 gpa, uint8** host, int* offset) {
		if (gpa < A20WindowSize) {
			*host = static_cast<uint8*>(lowHost);
			*offset = static_cast<int>(gpa);
			return true;
		}

		if (gpa >= ExtendedRamBase && gpa < ExtendedRamBase + A20WindowSize) {
			*host = static_cast<uint8*>(a20Enabled ? hmaHost : lowHost);
			*offset = static_cast<int>(gpa - ExtendedRamBase);
			return true;
		}

		*host = nullptr;
		*offset = 0;
		return false;
	}

	GuestMemory* FindRegion(uint64 gpa) {
		for (GuestMemory* region : guestRegions)
			if (region != nullptr && region->Contains(gpa))
				return region;
	
		return nullptr;
	}

	bool ReadGuestByte(uint64 gpa, uint8* value) {
		uint8* host = nullptr;
		int offset = 0;
		if (GetHostAddress(gpa, &host, &offset)) {
			*value = host[offset];
			return true;
		}

		GuestMemory* region = FindRegion(gpa);
		if (region == nullptr) {
			*value = 0xFF;
			return false;
		}

		*value = region->Read(gpa);
		return true;
	}

	void WriteGuestByte(uint64 gpa, uint8 value) {
		uint8* host = nullptr;
		int offset = 0;
		if (GetHostAddress(gpa, &host, &offset)) {
			host[offset] = value;
			return;
		}

		if (GuestMemory* region = FindRegion(gpa))
			region->Write(gpa, value);
	}

	uint32 ReadGuest(uint64 gpa, int size) {
		uint32 value = 0;
		for (int i = 0; i < size; i++) {
			uint8 b = 0;
			ReadGuestByte(gpa + static_cast<uint64>(i), &b);
			value |= static_cast<uint32>(b) << (8 * i);
		}

		return value;
	}

	void WriteGuest(uint64 gpa, uint32 value, int size) {
		for (int i = 0; i < size; i++)
			WriteGuestByte(gpa + static_cast<uint64>(i), static_cast<uint8>(value >> (8 * i)));
	}

	bool TranslateGva(WHV_PARTITION_HANDLE partition, uint64 gva, bool paging, WHV_TRANSLATE_GVA_FLAGS translateFlags,
		uint64& cachedGvaPage, uint64& cachedGpaPage, uint64& gpa) {
		if (!paging) {
			gpa = gva & 0xFFFFFFFFULL;
			return true;
		}

		uint64 page = gva & ~0xFFFULL;
		if (page != cachedGvaPage) {
			WHV_TRANSLATE_GVA_RESULT result{};
			WHV_GUEST_PHYSICAL_ADDRESS pageGpa = 0;
			HRESULT hr = WHvTranslateGva(partition, 0, page, translateFlags, &result, &pageGpa);
			lastTranslate = hr < 0 ? -1 : static_cast<int>(result.ResultCode);
			if (hr < 0 || result.ResultCode != WHvTranslateGvaResultSuccess) {
				gpa = 0;
				return false;
			}

			cachedGvaPage = page;
			cachedGpaPage = pageGpa & ~0xFFFULL;
		}

		gpa = cachedGpaPage | (gva & 0xFFF);
		return true;
	}

	uint32 ReadMemForEmulation(uint64 gpa, int size) {
		uint32 value = 0;
		for (int i = 0; i < size; i++) {
			uint64 a = gpa + static_cast<uint64>(i);
			uint8 b = 0;

			if (a >= 0xA0000 && a < 0xC0000)
				b = ioBus->GetVga().ReadMemory(static_cast<uint32>(a));
			else
				ReadGuestByte(a, &b);
			value |= static_cast<uint32>(b) << (8 * i);
		}
		return value;
	}

	void WriteMemForEmulation(uint64 gpa, uint32 value, int size) {
		for (int i = 0; i < size; i++) {
			uint64 a = gpa + static_cast<uint64>(i);
			uint8 b = static_cast<uint8>(value >> (8 * i));

			if (a >= 0xA0000 && a < 0xC0000)
				ioBus->GetVga().WriteMemory(static_cast<uint32>(a), b);
			else
				WriteGuestByte(a, b);
		}
	}

	int GetAccessSize(const WHV_X64_IO_PORT_ACCESS_CONTEXT& ioCtx) {
		int encoded = static_cast<int>(ioCtx.AccessInfo.AccessSize);
		return encoded == 1 ? 1 : encoded == 2 ? 2 : encoded == 4 ? 4 : 0;
	}

	std::vector<uint8> ReadGuestLinearBytes(WHV_PARTITION_HANDLE partition, uint64 linear, int count, bool paging) {
		std::vector<uint8> buffer;
		uint64 cachedGva = UINT64_MAX;
		uint64 cachedGpa = 0;

		for (int got = 0; got < count; got++) {
			uint64 address = (linear + static_cast<uint64>(got)) & 0xFFFFFFFFULL;
			uint64 gpa = 0;

			if (!TranslateGva(partition, address, paging, WHvTranslateGvaFlagValidateExecute, cachedGva, cachedGpa, gpa))
				break;

			uint8 value = 0;
			if (!ReadGuestByte(gpa, &value))
				break;

			buffer.push_back(value);
		}
		return buffer;
	}

	std::vector<uint8> FetchInstructionBytes(WHV_PARTITION_HANDLE partition, const WHV_RUN_VP_EXIT_CONTEXT& exitContext, uint64 rip) {
		uint64 csBase = exitContext.VpContext.Cs.Base;
		bool paging = (GetRegister(partition, WHvX64RegisterCr0) & 0x80000000ULL) != 0;
		uint64 linear = (csBase + rip) & 0xFFFFFFFFULL;
		return ReadGuestLinearBytes(partition, linear, 15, paging);
	}

	bool AdvanceInstrPointer(WHV_PARTITION_HANDLE partition, const WHV_RUN_VP_EXIT_CONTEXT& exitContext, uint64 rip) {
		std::vector<uint8> code = FetchInstructionBytes(partition, exitContext, rip);
		bool codeSegment32 = (exitContext.VpContext.Cs.Attributes & 0x4000) != 0;
		DecodedInstruction instruction{};

		if (!X86Decoder::Decode(std::span<const uint8>(code.data(), code.size()), codeSegment32, instruction))
			return false;

		if (instruction.Length < 1 || instruction.Length > 15)
			return false;

		SetRegisters(partition, { WHvX64RegisterRip }, { MakeRegister(rip + static_cast<uint64>(instruction.Length)) });
		return true;
	}

	bool HandleStringIo(WHV_PARTITION_HANDLE partition, const WHV_RUN_VP_EXIT_CONTEXT& exitContext,
		uint16 port, bool isWrite, int size, bool rep) {
		const auto& ioCtx = exitContext.IoPortAccess;
		uint64 rcx = ioCtx.Rcx;
		uint64 rsi = ioCtx.Rsi;
		uint64 rdi = ioCtx.Rdi;
		uint64 rflags = exitContext.VpContext.Rflags;

		bool backwards = (rflags & 0x400) != 0;

		bool segments = (exitContext.VpContext.Cs.Attributes & 0x4000) != 0;
		std::vector<uint8> code = FetchInstructionBytes(partition, exitContext, exitContext.VpContext.Rip);

		bool override = false;
		WHV_REGISTER_NAME segmentOverride = WHvX64RegisterEs;
		bool hasOverride = false;

		for (size_t i = 0; i < code.size() && i < 15; i++) {
			uint8 b = code[i];
			if (b == 0x67)
				override = true;
			else if (b == 0x26) {
				segmentOverride = WHvX64RegisterEs; hasOverride = true;
			}
			else if (b == 0x2E) {
				segmentOverride = WHvX64RegisterCs; hasOverride = true;
			}
			else if (b == 0x36) {
				segmentOverride = WHvX64RegisterSs; hasOverride = true;
			}
			else if (b == 0x3E) {
				segmentOverride = WHvX64RegisterDs; hasOverride = true;
			}
			else if (b == 0x64) {
				segmentOverride = WHvX64RegisterFs; hasOverride = true;
			}
			else if (b == 0x65) {
				segmentOverride = WHvX64RegisterGs; hasOverride = true;
			}
			else if (b == 0x66 || b == 0xF2 || b == 0xF3) {

			}
			else
				break;
		}

		uint64 mask = (segments ^ override) ? 0xFFFFFFFFULL : 0xFFFFULL;
		uint64 segBase = isWrite ? (hasOverride ? GetRegister(partition, segmentOverride) : ioCtx.Ds.Base) : ioCtx.Es.Base;

		uint64 count = rep ? (rcx & mask) : 1;
		int64_t step = backwards ? -size : size;

		uint64 cachedGvaPage = UINT64_MAX;
		uint64 cachedGpaPage = 0;
		bool paging = (GetRegister(partition, WHvX64RegisterCr0) & 0x80000000ULL) != 0;
		WHV_TRANSLATE_GVA_FLAGS flags = isWrite ? WHvTranslateGvaFlagValidateRead : WHvTranslateGvaFlagValidateWrite;

		for (uint64 n = 0; n < count; n++) {
			uint64 offset = (isWrite ? rsi : rdi) & mask;
			uint64 linear = (segBase + offset) & 0xFFFFFFFFULL;
			uint64 gpa = 0;

			if (!TranslateGva(partition, linear, paging, flags, cachedGvaPage, cachedGpaPage, gpa)) {
				if (!paging || (lastTranslate != 1 && lastTranslate != 2))
					return false;

				SetRegisters(partition, { WHvX64RegisterRcx, WHvX64RegisterRsi, WHvX64RegisterRdi }, { MakeRegister(rcx), MakeRegister(rsi), MakeRegister(rdi) });

				bool user = (exitContext.VpContext.Cs.Selector & 3) == 3;
				uint64 errorCode = (lastTranslate == 2 ? 1ULL : 0ULL) | (isWrite ? 0ULL : 2ULL) | (user ? 4ULL : 0ULL);
				SetRegisters(partition, { WHvX64RegisterCr2 }, { MakeRegister(linear) });
				SetRegisters(partition, { WHvRegisterPendingInterruption }, { MakeRegister(1ULL | (3ULL << 1) | (14ULL << 16) | (1ULL << 4) | (errorCode << 32)) });
				return true;
			}

			if (isWrite) {
				ioBus->Write(port, ReadGuest(gpa, size), size);
				rsi = (rsi & ~mask) | ((rsi + static_cast<uint64>(step)) & mask);
			}
			else {
				WriteGuest(gpa, ioBus->Read(port, size), size);
				rdi = (rdi & ~mask) | ((rdi + static_cast<uint64>(step)) & mask);
			}

			if (rep)
				rcx = (rcx & ~mask) | ((rcx - 1) & mask);
		}

		SetRegisters(partition, { WHvX64RegisterRcx, WHvX64RegisterRsi, WHvX64RegisterRdi }, { MakeRegister(rcx), MakeRegister(rsi), MakeRegister(rdi) });
		return AdvanceInstrPointer(partition, exitContext, exitContext.VpContext.Rip);
	}

	bool HandleIoExit(WHV_PARTITION_HANDLE partition, const WHV_RUN_VP_EXIT_CONTEXT& exitContext) {
		const auto& ioCtx = exitContext.IoPortAccess;
		uint16 port = ioCtx.PortNumber;

		bool isWrite = ioCtx.AccessInfo.IsWrite != 0;
		bool stringOperation = ioCtx.AccessInfo.StringOp != 0;
		bool repPrefix = ioCtx.AccessInfo.RepPrefix != 0;
		int size = GetAccessSize(ioCtx);

		if (size == 0)
			return false;

		if (stringOperation)
			return HandleStringIo(partition, exitContext, port, isWrite, size, repPrefix);

		uint64 rax = ioCtx.Rax;
		uint64 mask = size == 1 ? 0xFFULL : size == 2 ? 0xFFFFULL : 0xFFFFFFFFULL;

		if (isWrite) {
			ioBus->Write(port, static_cast<uint32>(rax & mask), size);
		}
		else {
			uint64 inputValue = ioBus->Read(port, size);
			rax = size == 4 ? inputValue : ((rax & ~mask) | (inputValue & mask));
			SetRegisters(partition, { WHvX64RegisterRax }, { MakeRegister(rax) });
		}

		return AdvanceInstrPointer(partition, exitContext, exitContext.VpContext.Rip);
	}

	uint32 GetRegisterOperand(WHV_PARTITION_HANDLE partition, int index, int size) {
		if (size == 1)
			return index < 4 ? static_cast<uint32>(GetRegister(partition, static_cast<WHV_REGISTER_NAME>(index)) & 0xFF) : static_cast<uint32>((GetRegister(partition, static_cast<WHV_REGISTER_NAME>(index - 4)) >> 8) & 0xFF);

		uint64 value = GetRegister(partition, static_cast<WHV_REGISTER_NAME>(index));
		return size == 2 ? static_cast<uint32>(value & 0xFFFF) : static_cast<uint32>(value & 0xFFFFFFFFULL);
	}

	void SetRegisterOperand(WHV_PARTITION_HANDLE partition, int index, uint32 value, int size) {
		if (size == 1)
			SetByteRegister(partition, index, static_cast<uint8>(value));
		else
			SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(index), value, size * 8);
	}

	uint32 ExecuteAlu(int op, uint32 a, uint32 b, int size, bool carryIn, uint64& flags) {
		uint64 mask = size == 1 ? 0xFFULL : size == 2 ? 0xFFFFULL : 0xFFFFFFFFULL;
		uint64 sign = (mask >> 1) + 1;
		uint64 ua = a & mask;
		uint64 ub = b & mask;
		uint64 r = 0;
		uint64 f = 0;
		uint64 carry = ((op == 2 || op == 3) && carryIn) ? 1ULL : 0ULL;

		switch (op) {
			case 0:
			case 2: {
				uint64 sum = ua + ub + carry;
				r = sum & mask;
				if (sum > mask)
					f |= 0x0001;
				if (((~(ua ^ ub)) & (ua ^ r) & sign) != 0)
					f |= 0x0800;
				if (((ua ^ ub ^ r) & 0x10) != 0)
					f |= 0x0010;
				break;
			}

			case 3:
			case 5:
			case 7: {
				r = (ua - ub - carry) & mask;
				if (ub + carry > ua)
					f |= 0x0001;
				if (((ua ^ ub) & (ua ^ r) & sign) != 0)
					f |= 0x0800;
				if (((ua ^ ub ^ r) & 0x10) != 0)
					f |= 0x0010;
				break;
			}

			case 1:
				r = (ua | ub) & mask;
				break;

			case 4:
				r = (ua & ub) & mask;
				break;

			default:
				r = (ua ^ ub) & mask;
				break;
			}

			if ((r & sign) != 0)
				f |= 0x0080;
			if (r == 0)
				f |= 0x0040;
			if ((std::popcount(static_cast<uint32>(r & 0xFF)) & 1) == 0)
				f |= 0x0004;

		flags = f;
		return static_cast<uint32>(r);
	}

	bool TryEmulateAluMemoryInstruction(WHV_PARTITION_HANDLE partition, const std::vector<uint8>& code, uint64 rip,
		uint64 gpa, bool codeSegment32, int length) {
		bool operandOverride = false;
		size_t index = 0;

		for (; index < code.size() && index < 15; index++) {
			uint8 prefix = code[index];
			if (prefix == 0x66)
				operandOverride = true;
			else if (prefix == 0x67 || prefix == 0xF2 || prefix == 0xF3 || prefix == 0x26 || prefix == 0x2E ||
				prefix == 0x36 || prefix == 0x3E || prefix == 0x64 || prefix == 0x65) {
			}
			else
				break;
		}

		if (index + 1 >= code.size() || length < 1 || static_cast<size_t>(length) > code.size())
			return false;

		uint8 op = code[index];
		int mod = code[index + 1] >> 6;
		int reg = (code[index + 1] >> 3) & 7;
		if (mod == 3)
			return false;

		int wideSize = (codeSegment32 ^ operandOverride) ? 4 : 2;
		int size = (op & 1) == 0 ? 1 : wideSize;

		constexpr int KindAlu = 1;
		constexpr int KindTest = 2;
		constexpr int KindXchg = 3;
		constexpr int KindGroup1 = 4;
		constexpr int KindGroup3 = 5;
		constexpr int KindIncDec = 6;
		int kind;

		if (op < 0x40 && (op & 7) < 4)
			kind = KindAlu;
		else if (op == 0x84 || op == 0x85)
			kind = KindTest;
		else if (op == 0x86 || op == 0x87)
			kind = KindXchg;
		else if (op == 0x80 || op == 0x81 || op == 0x83)
			kind = KindGroup1;
		else if ((op == 0xF6 || op == 0xF7) && reg <= 3)
			kind = KindGroup3;
		else if (op == 0xFE || (op == 0xFF && reg <= 1))
			kind = KindIncDec;
		else
			return false;

		int immediateSize = op == 0x81 ? size : 1;
		bool needsImmediate = kind == KindGroup1 || (kind == KindGroup3 && reg <= 1);
		if (kind == KindGroup3 && op == 0xF7)
			immediateSize = size;
		if (needsImmediate && length < immediateSize)
			return false;

		uint32 immediate = 0;
		if (needsImmediate) {
			if (op == 0x83) {
				immediate = static_cast<uint32>(static_cast<int32_t>(static_cast<int8_t>(code[static_cast<size_t>(length) - 1])));
			}
			else {
				for (int i = 0; i < immediateSize; i++)
					immediate |= static_cast<uint32>(code[static_cast<size_t>(length - immediateSize + i)]) << (8 * i);
			}
		}

		uint64 rflags = GetRegister(partition, WHvX64RegisterRflags);
		bool carry = (rflags & 1) != 0;
		uint64 newFlags = 0;
		uint64 flagMask = 0x08D5;
		uint32 memory = ReadMemForEmulation(gpa, size);

		switch (kind) {
		case KindAlu: {
			int aluOp = op >> 3;
			bool toRegister = (op & 2) != 0;
			uint32 regValue = GetRegisterOperand(partition, reg, size);
			uint32 result = toRegister ? ExecuteAlu(aluOp, regValue, memory, size, carry, newFlags) : ExecuteAlu(aluOp, memory, regValue, size, carry, newFlags);

			if (aluOp != 7) {
				if (toRegister)
					SetRegisterOperand(partition, reg, result, size);
				else
					WriteMemForEmulation(gpa, result, size);
			}
			break;
		}

		case KindTest:
			ExecuteAlu(4, memory, GetRegisterOperand(partition, reg, size), size, carry, newFlags);
			break;

		case KindXchg: {
			uint32 regValue = GetRegisterOperand(partition, reg, size);
			WriteMemForEmulation(gpa, regValue, size);
			SetRegisterOperand(partition, reg, memory, size);
			flagMask = 0;
			break;
		}

		case KindGroup1: {
			uint32 result = ExecuteAlu(reg, memory, immediate, size, carry, newFlags);
			if (reg != 7)
				WriteMemForEmulation(gpa, result, size);
			break;
		}

		case KindGroup3:
			if (reg <= 1) {
				ExecuteAlu(4, memory, immediate, size, carry, newFlags);
			}
			else if (reg == 2) {
				WriteMemForEmulation(gpa, ~memory, size);
				flagMask = 0;
			}
			else {
				uint32 result = ExecuteAlu(5, 0, memory, size, false, newFlags);
				WriteMemForEmulation(gpa, result, size);
			}
			break;

		default: {
			uint32 result = ExecuteAlu(reg == 0 ? 0 : 5, memory, 1, size, false, newFlags);
			newFlags = (newFlags & ~1ULL) | (carry ? 1ULL : 0ULL);
			WriteMemForEmulation(gpa, result, size);
			break;
		}
		}

		rflags = (rflags & ~flagMask) | newFlags;
		SetRegisters(partition, { WHvX64RegisterRflags, WHvX64RegisterRip }, { MakeRegister(rflags), MakeRegister(rip + static_cast<uint64>(length)) });
		return true;
	}

	bool TryEmulateStringInstruction(WHV_PARTITION_HANDLE partition, const WHV_RUN_VP_EXIT_CONTEXT& exitContext,
		const std::vector<uint8>& code, uint64 rip, bool codeSegment32) {
		bool addressOverride = false;
		bool operandOverride = false;
		bool rep = false;
		WHV_REGISTER_NAME segmentOverride = WHvX64RegisterEs;
		bool hasSegmentOverride = false;
		size_t index = 0;

		for (; index < code.size() && index < 15; index++) {
			uint8 b = code[index];
			if (b == 0x67)
				addressOverride = true;
			else if (b == 0x66)
				operandOverride = true;
			else if (b == 0xF2 || b == 0xF3)
				rep = true;
			else if (b == 0x26) { segmentOverride = WHvX64RegisterEs; hasSegmentOverride = true; }
			else if (b == 0x2E) { segmentOverride = WHvX64RegisterCs; hasSegmentOverride = true; }
			else if (b == 0x36) { segmentOverride = WHvX64RegisterSs; hasSegmentOverride = true; }
			else if (b == 0x3E) { segmentOverride = WHvX64RegisterDs; hasSegmentOverride = true; }
			else if (b == 0x64) { segmentOverride = WHvX64RegisterFs; hasSegmentOverride = true; }
			else if (b == 0x65) { segmentOverride = WHvX64RegisterGs; hasSegmentOverride = true; }
			else
				break;
		}

		if (index >= code.size())
			return false;

		uint8 opcode = code[index];
		bool isMovs = opcode == 0xA4 || opcode == 0xA5;
		bool isStos = opcode == 0xAA || opcode == 0xAB;
		bool isLods = opcode == 0xAC || opcode == 0xAD;
		if (!isMovs && !isStos && !isLods)
			return false;

		int size = (opcode & 1) == 0 ? 1 : ((codeSegment32 ^ operandOverride) ? 4 : 2);
		uint64 addressMask = (codeSegment32 ^ addressOverride) ? 0xFFFFFFFFULL : 0xFFFFULL;
		uint64 sizeMask = size == 1 ? 0xFFULL : size == 2 ? 0xFFFFULL : 0xFFFFFFFFULL;

		uint64 rcx = GetRegister(partition, WHvX64RegisterRcx);
		uint64 rsi = GetRegister(partition, WHvX64RegisterRsi);
		uint64 rdi = GetRegister(partition, WHvX64RegisterRdi);
		uint64 rax = GetRegister(partition, WHvX64RegisterRax);
		bool backwards = (exitContext.VpContext.Rflags & 0x400) != 0;
		int64_t step = backwards ? -size : size;

		uint64 srcBase = (isMovs || isLods) ? GetRegister(partition, hasSegmentOverride ? segmentOverride : WHvX64RegisterDs) : 0;
		uint64 dstBase = (isMovs || isStos) ? GetRegister(partition, WHvX64RegisterEs) : 0;

		bool paging = (GetRegister(partition, WHvX64RegisterCr0) & 0x80000000ULL) != 0;
		uint64 srcGva = UINT64_MAX;
		uint64 srcGpaPage = 0;
		uint64 dstGva = UINT64_MAX;
		uint64 dstGpaPage = 0;

		uint64 count = rep ? (rcx & addressMask) : 1;
		uint32 lastValue = 0;

		for (uint64 n = 0; n < count; n++) {
			uint32 value = static_cast<uint32>(rax & sizeMask);

			if (isMovs || isLods) {
				uint64 linear = (srcBase + (rsi & addressMask)) & 0xFFFFFFFFULL;
				uint64 srcGpa = 0;
				if (!TranslateGva(partition, linear, paging, WHvTranslateGvaFlagValidateRead, srcGva, srcGpaPage, srcGpa))
					return false;

				value = ReadMemForEmulation(srcGpa, size);
				lastValue = value;
				rsi = (rsi & ~addressMask) | ((rsi + static_cast<uint64>(step)) & addressMask);
			}

			if (isMovs || isStos) {
				uint64 linear = (dstBase + (rdi & addressMask)) & 0xFFFFFFFFULL;
				uint64 dstGpa = 0;
				if (!TranslateGva(partition, linear, paging, WHvTranslateGvaFlagValidateWrite, dstGva, dstGpaPage, dstGpa))
					return false;

				WriteMemForEmulation(dstGpa, value, size);
				rdi = (rdi & ~addressMask) | ((rdi + static_cast<uint64>(step)) & addressMask);
			}

			if (rep)
				rcx = (rcx & ~addressMask) | ((rcx - 1) & addressMask);
		}

		if (isLods && count > 0)
			SetGeneralRegister(partition, WHvX64RegisterRax, lastValue, size * 8);

		DecodedInstruction instruction{};
		int length = X86Decoder::Decode(std::span<const uint8>(code.data(), code.size()), codeSegment32, instruction) && instruction.Length > 0 ? instruction.Length : static_cast<int>(index) + 1;

		SetRegisters(partition, { WHvX64RegisterRcx, WHvX64RegisterRsi, WHvX64RegisterRdi, WHvX64RegisterRip }, { MakeRegister(rcx), MakeRegister(rsi), MakeRegister(rdi), MakeRegister(rip + static_cast<uint64>(length)) });
		return true;
	}

	int GetMemoryOperandSize(const DecodedInstruction& instruction) {
		int bits = instruction.Bits;
		int defaultSize = bits >= 8 ? bits / 8 : 1;

		if (instruction.TwoByte) {
			switch (instruction.Opcode2) {
			case 0xB6:
			case 0xBE:
				return 1;

			case 0xB7:
			case 0xBF:
				return 2;

			default:
				return defaultSize;
			}
		}

		int op = instruction.Opcode;
		bool byteOperation = op == 0x88 || op == 0x8A || op == 0xA0 || op == 0xA2 || op == 0xC6;
		return byteOperation ? 1 : defaultSize;
	}

	void WriteInstrDestination(WHV_PARTITION_HANDLE partition, const DecodedInstruction& instruction, uint32 value, int size) {
		if (instruction.TwoByte) {
			switch (instruction.Opcode2) {
			case 0xB6:
			case 0xB7:
				SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(instruction.Reg), value, instruction.Bits);
				return;

			case 0xBE:
				SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(instruction.Reg), static_cast<uint32>(static_cast<int32_t>(static_cast<int8_t>(value))), instruction.Bits);
				return;

			case 0xBF:
				SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(instruction.Reg), static_cast<uint32>(static_cast<int32_t>(static_cast<int16_t>(value))), instruction.Bits);
				return;
			}
		}

		if (!instruction.TwoByte) {
			if (instruction.Opcode == 0xA0 || instruction.Opcode == 0xA1) {
				SetGeneralRegister(partition, WHvX64RegisterRax, value, size * 8);
				return;
			}
			if (instruction.Opcode == 0x8A || instruction.Opcode == 0x8B) {
				if (size == 1 && instruction.Opcode == 0x8A)
					SetByteRegister(partition, instruction.Reg, static_cast<uint8>(value));
				else
					SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(instruction.Reg), value, size * 8);
				return;
			}
		}

		SetGeneralRegister(partition, WHvX64RegisterRax, value, size * 8);
	}

	uint32 ReadInstrSourceValue(WHV_PARTITION_HANDLE partition, const DecodedInstruction& instruction,
		const std::vector<uint8>& code, int size) {
		uint64 rax = GetRegister(partition, WHvX64RegisterRax);
		if (!instruction.TwoByte) {
			if ((instruction.Opcode == 0xC6 || instruction.Opcode == 0xC7) && instruction.Length >= size &&
				static_cast<size_t>(instruction.Length) <= code.size()) {
				uint32 immediate = 0;
				for (int i = 0; i < size; i++)
					immediate |= static_cast<uint32>(code[static_cast<size_t>(instruction.Length - size + i)]) << (8 * i);
				return immediate;
			}

			if (instruction.Opcode == 0xA2 || instruction.Opcode == 0xA3 || instruction.Opcode == 0xAA || instruction.Opcode == 0xAB)
				return static_cast<uint32>(rax);

			if (instruction.Opcode == 0x88 || instruction.Opcode == 0x89) {
				int reg = instruction.Reg;
				if (instruction.Opcode == 0x88 && reg < 4)
					return static_cast<uint32>(GetRegister(partition, static_cast<WHV_REGISTER_NAME>(reg)) & 0xFF);
				if (instruction.Opcode == 0x88 && reg >= 4)
					return static_cast<uint32>((GetRegister(partition, static_cast<WHV_REGISTER_NAME>(reg - 4)) >> 8) & 0xFF);
				return static_cast<uint32>(GetRegister(partition, static_cast<WHV_REGISTER_NAME>(reg)));
			}
		}
		return static_cast<uint32>(rax);
	}

	void HandleUnmappedMemory(WHV_PARTITION_HANDLE partition, const DecodedInstruction& instruction, const std::vector<uint8>& code) {
		int bits = instruction.Bits;

		if (!instruction.TwoByte && (instruction.Opcode == 0x80 || instruction.Opcode == 0x81 || instruction.Opcode == 0x83) && instruction.Reg == 7) {
			int size = instruction.Opcode == 0x80 ? 8 : bits;
			int immBytes = instruction.Opcode == 0x81 ? size / 8 : 1;
			int immIndex = instruction.Length - immBytes;
			uint64 mask = size == 8 ? 0xFFULL : size == 16 ? 0xFFFFULL : 0xFFFFFFFFULL;

			if (immIndex < 0 || static_cast<size_t>(immIndex + immBytes) > code.size())
				return;

			uint64 immediate = 0;
			if (instruction.Opcode == 0x83) {
				immediate = static_cast<uint64>(static_cast<int64_t>(static_cast<int8_t>(code[static_cast<size_t>(immIndex)]))) & mask;
			}
			else {
				for (int i = 0; i < immBytes; i++)
					immediate |= static_cast<uint64>(code[static_cast<size_t>(immIndex + i)]) << (8 * i);
				immediate &= mask;
			}

			uint64 a = mask;
			uint64 r = (a - immediate) & mask;
			uint64 flags = 0;
			if (a < immediate)
				flags |= 0x0001;
			if ((std::popcount(static_cast<uint32>(r & 0xFF)) & 1) == 0)
				flags |= 0x0004;
			if (((a ^ immediate ^ r) & 0x10) != 0)
				flags |= 0x0010;
			if (r == 0)
				flags |= 0x0040;
			if (((r >> (size - 1)) & 1) != 0)
				flags |= 0x0080;
			if (((((a ^ immediate) & (a ^ r)) >> (size - 1)) & 1) != 0)
				flags |= 0x0800;

			uint64 rflags = GetRegister(partition, WHvX64RegisterRflags);
			rflags = (rflags & ~0x08D5ULL) | flags;
			SetRegisters(partition, { WHvX64RegisterRflags }, { MakeRegister(rflags) });
			return;
		}

		if (!instruction.TwoByte) {
			switch (instruction.Opcode) {
				case 0xA0: SetByteRegister(partition, 0, 0xFF); return;
				case 0xA1: SetGeneralRegister(partition, WHvX64RegisterRax, 0xFFFFFFFFULL, bits); return;
				case 0x8A: SetByteRegister(partition, instruction.Reg, 0xFF); return;
				case 0x8B: SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(instruction.Reg), 0xFFFFFFFFULL, bits); return;
			}
		}
		else {
			switch (instruction.Opcode2) {
				case 0xB6: SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(instruction.Reg), 0xFF, bits); return;
				case 0xB7: SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(instruction.Reg), 0xFFFF, bits); return;
				case 0xBE:
				case 0xBF: SetGeneralRegister(partition, static_cast<WHV_REGISTER_NAME>(instruction.Reg), 0xFFFFFFFFULL, bits); return;
			}
		}
	}

	bool HandleMemoryAccess(WHV_PARTITION_HANDLE partition, const WHV_RUN_VP_EXIT_CONTEXT& exitContext) {
		const auto& memCtx = exitContext.MemoryAccess;
		int accessType = static_cast<int>(memCtx.AccessInfo.AsUINT32 & 0x3);
		uint64 gpa = memCtx.Gpa;
		uint64 rip = exitContext.VpContext.Rip;

		if (accessType == 2)
			return false;

		std::vector<uint8> code = FetchInstructionBytes(partition, exitContext, rip);
		bool codeSegment32 = (exitContext.VpContext.Cs.Attributes & 0x4000) != 0;

		if (gpa >= 0xA0000 && gpa < 0xC0000 && TryEmulateStringInstruction(partition, exitContext, code, rip, codeSegment32))
			return true;

		DecodedInstruction instruction = {};
		if (!X86Decoder::Decode(std::span<const uint8>(code.data(), code.size()), codeSegment32, instruction))
			return false;

		int length = instruction.Length;

		if (gpa >= 0xA0000 && gpa < 0xC0000) {
			if (TryEmulateAluMemoryInstruction(partition, code, rip, gpa, codeSegment32, length))
				return true;

			int size = GetMemoryOperandSize(instruction);

			if (accessType == 0) {
				uint32 value = 0;
				for (int i = 0; i < size; i++) {
					uint8 b = ioBus->GetVga().ReadMemory(static_cast<uint32>(gpa + static_cast<uint64>(i)));
					value |= static_cast<uint32>(b) << (8 * i);
				}
				WriteInstrDestination(partition, instruction, value, size);
			}
			else {
				uint32 value = ReadInstrSourceValue(partition, instruction, code, size);
				for (int i = 0; i < size; i++)
					ioBus->GetVga().WriteMemory(static_cast<uint32>(gpa + static_cast<uint64>(i)), static_cast<uint8>(value >> (8 * i)));
			}

			SetRegisters(partition, { WHvX64RegisterRip }, { MakeRegister(rip + static_cast<uint64>(length)) });
			return true;
		}

		if (accessType == 0)
			HandleUnmappedMemory(partition, instruction, code);

		SetRegisters(partition, { WHvX64RegisterRip }, { MakeRegister(rip + static_cast<uint64>(length)) });
		return true;
	}

	bool HandleException(WHV_PARTITION_HANDLE partition, const WHV_RUN_VP_EXIT_CONTEXT& exitContext, uint64 rip) {
		const auto& excCtx = exitContext.VpException;
		std::vector<uint8> ib = FetchInstructionBytes(partition, exitContext, rip);
		if (ib.size() > 16)
			ib.resize(16);

		uint8 vec = static_cast<uint8>(excCtx.ExceptionType);
		if (vec == 6) {
			size_t k = 0;
			while (k < ib.size() && (ib[k] == 0x66 || ib[k] == 0x67 || ib[k] == 0x2E || ib[k] == 0x36 || ib[k] == 0x3E || ib[k] == 0x26 || ib[k] == 0x64 || ib[k] == 0x65))
				k++;

			if (k + 1 < ib.size() && ib[k] == 0xC4 && ib[k + 1] == 0xC4) {
				WHV_REGISTER_VALUE bop = MakeRegister(1ULL | (3ULL << 1) | (6ULL << 16));
				WHV_REGISTER_NAME bopName = WHvRegisterPendingInterruption;
				return WHvSetVirtualProcessorRegisters(partition, 0, &bopName, 1, &bop) >= 0;
			}
		}

		uint32 ec = excCtx.ErrorCode;
		uint16 exState = exitContext.VpContext.ExecutionState.AsUINT16;
		bool pe = (exState & 0x4) != 0;
		if (vec == 1)
			return true;

		bool errorCode = pe && (vec == 8 || vec == 10 || vec == 11 || vec == 12 || vec == 13 || vec == 14 || vec == 17);
		uint64 pending = 1ULL | (3ULL << 1) | (static_cast<uint64>(vec) << 16);
		if (errorCode)
			pending |= (1ULL << 4) | (static_cast<uint64>(ec) << 32);

		WHV_REGISTER_VALUE value = MakeRegister(pending);
		WHV_REGISTER_NAME name = WHvRegisterPendingInterruption;
		return WHvSetVirtualProcessorRegisters(partition, 0, &name, 1, &value) >= 0;
	}

	bool WaitForInterrupt(std::atomic<bool>& stopFlag) {
		auto haltStart = std::chrono::steady_clock::now();
		while (!stopFlag.load() && !cpuResetRequested.load()) {
			ioBus->UpdateDevices();
			if (ioBus->PendingInterrupt())
				return true;

			if (std::chrono::steady_clock::now() - haltStart > std::chrono::seconds(2))
				return false;

			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return false;
	}

	int64_t QpcNow() {
		LARGE_INTEGER v;
		QueryPerformanceCounter(&v);
		return v.QuadPart;
	}

	int64_t QpcFrequency() {
		static int64_t f = []() {
			LARGE_INTEGER v;
			QueryPerformanceFrequency(&v);
			return v.QuadPart;
		}();
		return f;
	}

	int throttlePercent = 100;
	int64_t throttleGuestTicks = 0;

	void ThrottleCpu() {
		int64_t frequency = QpcFrequency();

		if (throttlePercent >= 100 || ioBus->GetVga().IsTextMode()) {
			throttleGuestTicks = 0;
			return;
		}

		if (throttleGuestTicks < frequency / 1000)
			return;

		int64_t pause = throttleGuestTicks * (100 - throttlePercent) / throttlePercent;
		throttleGuestTicks = 0;

		int64_t until = QpcNow() + (std::min)(pause, frequency / 20);
		while (QpcNow() < until)
			std::this_thread::yield();
	}

	void DisposeAll() {
		std::call_once(disposeOnceFlag, []() {
			std::lock_guard<std::mutex> lock(disposeMutex);

			kickRunning.store(false);
			if (kickThread.joinable() && std::this_thread::get_id() != kickThread.get_id())
				kickThread.join();

			if (activePartition != nullptr)
				WHvCancelRunVirtualProcessor(activePartition, 0, 0);

			ioBus->Dispose();

			biosHighMemory.reset();
			biosLowMemory.reset();
			extendedRam.reset();
			reservedLowMemory.reset();
			lowRam.reset();
			guestRegions.clear();

			if (activePartition != nullptr) {
				if (processorCreated.exchange(false))
					WHvDeleteVirtualProcessor(activePartition, 0);
				WHvDeletePartition(activePartition);
				activePartition = nullptr;
			}

			if (lowHost != nullptr) {
				VirtualFree(lowHost, 0, MEM_RELEASE);
				lowHost = nullptr;
			}

			if (hmaHost != nullptr) {
				VirtualFree(hmaHost, 0, MEM_RELEASE);
				hmaHost = nullptr;
			}

			timeEndPeriod(1);
		});
	}

	void RunCpu(WHV_PARTITION_HANDLE partition, std::atomic<bool>& stopFlag, VgaWindow& window) {
		WHV_RUN_VP_EXIT_CONTEXT exitContext{};

		while (!stopFlag.load()) {
			ioBus->UpdateDevices();

			if (ioBus->PendingInterrupt())
				TryInterrupt(partition);

			std::memset(&exitContext, 0, sizeof(exitContext));

			int64_t guestStart = QpcNow();
			HRESULT result = WHvRunVirtualProcessor(partition, 0, &exitContext, sizeof(exitContext));
			throttleGuestTicks += QpcNow() - guestStart;

			if (stopFlag.load())
				return;

			Check(result, "WHvRunVirtualProcessor");

			int reason = static_cast<int>(exitContext.ExitReason);
			uint64 rip = exitContext.VpContext.Rip;

			bool handled = false;

			switch (reason) {
				case WHvRunVpExitReasonX64IoPortAccess:
					handled = HandleIoExit(partition, exitContext);
					break;

				case WHvRunVpExitReasonMemoryAccess:
					handled = HandleMemoryAccess(partition, exitContext);
					break;

				case WHvRunVpExitReasonCanceled:
				case WHvRunVpExitReasonX64InterruptWindow:
					handled = true;
					break;

				case WHvRunVpExitReasonX64Halt: {
					uint64 rflags = exitContext.VpContext.Rflags;
					if ((rflags & 0x200) == 0) {
						stopFlag.store(true);
						window.CloseFromWorker();
						return;
					}

					if (!WaitForInterrupt(stopFlag)) {
						stopFlag.store(true);
						window.CloseFromWorker();
						return;
					}
					handled = true;
					break;
				}

				case WHvRunVpExitReasonException:
					handled = HandleException(partition, exitContext, rip);
					break;

				default:
					stopFlag.store(true);
					window.CloseFromWorker();
					return;
			}

			if (!handled) {
				stopFlag.store(true);
				window.CloseFromWorker();
				return;
			}

			ThrottleCpu();

			if (cpuResetRequested.exchange(false))
				ResetVcpu(partition);
		}
	}
}

int Program::MainEntry() {
	std::filesystem::create_directory("Files");
	ioBus = std::make_unique<IoPortBus>();

	bool initialized = false;
	timeBeginPeriod(1);
	initialized = true;
	ioBus->cpuResetRequested = []() { cpuResetRequested.store(true); };

	try {
		biosImage = LoadBios();

		Check(WHvCreatePartition(&activePartition), "WHvCreatePartition");

		UINT32 processorCount = 1;
		Check(WHvSetPartitionProperty(activePartition, WHvPartitionPropertyCodeProcessorCount, &processorCount, sizeof(processorCount)), "WHvSetPartitionProperty");

		WHV_EXTENDED_VM_EXITS extendedExits{};
		extendedExits.ExceptionExit = 1;
		Check(WHvSetPartitionProperty(activePartition, WHvPartitionPropertyCodeExtendedVmExits, &extendedExits, sizeof(extendedExits)), "ExtendedVmExits");

		Check(WHvSetupPartition(activePartition), "WHvSetupPartition");

		lowHost = AllocatePages(A20WindowSize);
		hmaHost = AllocatePages(A20WindowSize);
		Check(WHvMapGpaRange(activePartition, lowHost, LowRamBase, A20WindowSize, MapFlagsReadWriteExecute), "WHvMapGpaRange (0-64 KB)");
		Check(WHvMapGpaRange(activePartition, hmaHost, ExtendedRamBase, A20WindowSize, MapFlagsReadWriteExecute), "WHvMapGpaRange (HMA)");
		ioBus->a20Changed = [](bool enabled) { SetA20(activePartition, enabled); };

		lowRam = std::make_unique<GuestMemory>(activePartition, LowRamBase + A20WindowSize, LowRamSize - A20WindowSize);
		reservedLowMemory = std::make_unique<GuestMemory>(activePartition, ReservedLowBase, ReservedLowSize);
		extendedRam = std::make_unique<GuestMemory>(activePartition, ExtendedRamBase + A20WindowSize, ExtendedRamSize - A20WindowSize);

		ioBus->GetVga().AttachMemory(lowRam.get());

		std::string vgaRomPath = FindFile("vgabios.bin");
		if (!vgaRomPath.empty()) {
			vgaRomImage = ReadFile(vgaRomPath);
			if (vgaRomImage.size() > 0x20000)
				throw std::runtime_error("vgabios.bin > 128 KB.");

			reservedLowMemory->Write(VgaRomBase, vgaRomImage);
		}

		int lowSize = (std::min)(static_cast<int>(biosImage.size()), 0x20000);
		uint64 biosHighBase = 0x100000000ULL - static_cast<uint64>(biosImage.size());
		uint64 biosLowBase = 0x00100000ULL - static_cast<uint64>(lowSize);

		biosLowMemory = std::make_unique<GuestMemory>(activePartition, biosLowBase, static_cast<uint64>(lowSize));
		biosLowMemory->Write(biosLowBase, std::span<const uint8>(biosImage.data() + (biosImage.size() - static_cast<size_t>(lowSize)), static_cast<size_t>(lowSize)));

		biosHighMemory = std::make_unique<GuestMemory>(activePartition, biosHighBase, static_cast<uint64>(biosImage.size()));
		biosHighMemory->Write(biosHighBase, biosImage);

		guestRegions = { lowRam.get(), reservedLowMemory.get(), extendedRam.get(), biosLowMemory.get(), biosHighMemory.get() };

		ioBus->AttachGuestMemory([](uint64 gpa) { return static_cast<uint8>(ReadGuest(gpa, 1)); }, [](uint64 gpa, uint8 value) { WriteGuest(gpa, value, 1); });

		Check(WHvCreateVirtualProcessor(activePartition, 0, 0), "WHvCreateVirtualProcessor");
		processorCreated.store(true);

		ioBus->GetVga().SetTextMode();
		static_cast<uint8*>(lowHost)[0x450] = 0;
		static_cast<uint8*>(lowHost)[0x451] = 0;

		InitResetState(activePartition);
		StartKickThread(activePartition);

		VgaWindow window(&ioBus->GetVga(), [](uint8 sc) { ioBus->QueueScanCode(sc); }, [](int x, int y, bool l, bool r, bool m) { ioBus->QueueMouse(x, y, l, r, m); });

		window.Run(
			[&window](std::atomic<bool>& stopFlag, HWND) {
				RunCpu(activePartition, stopFlag, window);
			},
			[]() {
				if (activePartition != nullptr)
					WHvCancelRunVirtualProcessor(activePartition, 0, 0);
			}
		);
	}
	catch (const std::exception& ex) {
		DisposeAll();
		std::wstring msg(ex.what(), ex.what() + std::strlen(ex.what()));
		MessageBoxW(nullptr, msg.c_str(), L"VMx86 - Critical Error", MB_OK | MB_ICONERROR);
		return 1;
	}

	if (initialized)
		DisposeAll();

	return 0;
}