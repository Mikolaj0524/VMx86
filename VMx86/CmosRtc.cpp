#include "CmosRtc.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>

CmosRtc::CmosRtc(std::function<void(int)> requestIrq, std::optional<std::string> filePath) : requestIrq(std::move(requestIrq)), filePath(std::move(filePath)) {
	if (!this->requestIrq)
		throw std::invalid_argument("[CMOS] RequestIrq cannot be empty.");

	if (!Load())
		InitDefaults();

	registers[RegisterA] &= static_cast<uint8>(~MaskUip);
	registers[RegisterC] = 0x00;
	registers[RegisterD] = 0x80;
	SyncClock();
}

void CmosRtc::InitDefaults() {
	registers.fill(0);
	registers[RegisterA] = 0x26;
	registers[RegisterB] = Mask24Hour;
	registers[RegisterD] = 0x80;
	registers[0x0E] = 0x00;
	registers[0x10] = 0x40;
	registers[0x12] = 0xF0;
	registers[0x19] = 47;

	constexpr uint32 cyl = 520;
	registers[0x1B] = static_cast<uint8>(cyl & 0xFFu);
	registers[0x1C] = static_cast<uint8>((cyl >> 8) & 0xFFu);
	registers[0x1D] = 16;
	registers[0x1E] = 0xFF;
	registers[0x1F] = 0xFF;
	registers[0x20] = 0x08;
	registers[0x21] = static_cast<uint8>(cyl & 0xFFu);
	registers[0x22] = static_cast<uint8>((cyl >> 8) & 0xFFu);
	registers[0x23] = 63;

	registers[0x14] = 0x23;
	registers[0x15] = 0x80;
	registers[0x16] = 0x02;
	registers[0x17] = 0x00;
	registers[0x18] = 0x3C;
	registers[0x30] = 0x00;
	registers[0x31] = 0x3C;
	registers[0x34] = 0x00;
	registers[0x35] = 0x01;
	registers[RegisterCentury] = 0x20;

	uint32 sum = 0;
	for (int i = 0x10; i <= 0x2D; ++i)
		sum += registers[i];

	registers[0x2E] = static_cast<uint8>((sum >> 8) & 0xFFu);
	registers[0x2F] = static_cast<uint8>(sum & 0xFFu);
}

bool CmosRtc::Load() {
	if (!filePath.has_value())
		return false;

	try {
		std::filesystem::path path(*filePath);
		if (!std::filesystem::exists(path))
			return false;

		std::ifstream file(path, std::ios::binary);
		if (!file)
			return false;

		file.read(reinterpret_cast<char*>(registers.data()), RegisterCount);
		return file.gcount() == RegisterCount;
	}
	catch (...) {
		return false;
	}
}

void CmosRtc::Save() {
	if (!registersDirty || !filePath.has_value())
		return;

	try {
		std::filesystem::path path(*filePath);
		if (path.has_parent_path())
			std::filesystem::create_directories(path.parent_path());

		std::ofstream file(path, std::ios::binary);
		if (!file)
			return;

		file.write(reinterpret_cast<char*>(registers.data()), RegisterCount);
		registersDirty = false;
	}
	catch (...) {
	}
}

void CmosRtc::Write(uint16 port, uint8 value) {
	switch (port) {
		case PortAddress:
			nmiDisabled = (value & MaskNmi) != 0;
			selectedRegister = static_cast<uint8>(value & MaskRegister);
			break;

		case PortData:
			Write(selectedRegister, value);
			break;

		default:
			throw std::out_of_range("[CMOS] Unsupported port: 0x" + std::to_string(port));
	}
}

uint8 CmosRtc::Read(uint16 port) {
	switch (port) {
		case PortAddress:
			return static_cast<uint8>(selectedRegister | (nmiDisabled ? MaskNmi : 0));

		case PortData:
			return Read(selectedRegister);

		default:
			throw std::out_of_range("[CMOS] Unsupported port: 0x" + std::to_string(port));
	}
}

void CmosRtc::Update() {
	auto now = std::chrono::steady_clock::now();
	double dt = std::chrono::duration<double>(now - lastTime).count();
	lastTime = now;

	if (dt <= 0.0)
		return;

	uint8 regA = registers[RegisterA];
	uint8 regB = registers[RegisterB];

	TickPeriodic(dt, regA, regB);
	TickClock(dt, regB);
}

void CmosRtc::TickPeriodic(double delta, uint8 regA, uint8 regB) {
	if ((regB & MaskPeriodic) == 0) {
		periodicAccumulator = 0.0;
		return;
	}

	int rate = regA & 0x0F;
	if (rate == 0)
		return;

	int shift = (rate <= 2) ? (rate + 6) : (rate - 1);
	double period = static_cast<double>(1u << shift) / 32768.0;

	periodicAccumulator += delta;
	while (periodicAccumulator >= period) {
		periodicAccumulator -= period;
		TriggerIrq(MaskPeriodic, MaskPeriodic);
	}
}

void CmosRtc::TickClock(double delta, uint8 regB) {
	secAccumulator += delta;
	while (secAccumulator >= 1.0) {
		secAccumulator -= 1.0;

		if ((regB & MaskNoUpdate) == 0)
			SyncClock();

		std::tm tm = GetTime();
		if (tm.tm_sec != lastSecond) {
			lastSecond = tm.tm_sec;
			CheckAlarm(tm);
			TriggerIrq(MaskUpdate, MaskUpdate);
		}
	}
}

void CmosRtc::CheckAlarm(const std::tm& tm) {
	bool binary = (registers[RegisterB] & MaskBinary) != 0;

	uint8 secA = registers[RegisterAlarmSec];
	uint8 minA = registers[RegisterAlarmMin];
	uint8 hourA = registers[RegisterAlarmHour];

	bool sec = (secA & 0xC0) == 0xC0 || Decode(secA, binary) == tm.tm_sec;
	bool min = (minA & 0xC0) == 0xC0 || Decode(minA, binary) == tm.tm_min;
	bool hour = (hourA & 0xC0) == 0xC0 || Decode(hourA, binary) == tm.tm_hour;

	if (sec && min && hour)
		TriggerIrq(MaskAlarm, MaskAlarm);
}

void CmosRtc::TriggerIrq(uint8 flag, uint8 mask) {
	registers[RegisterC] |= flag;

	if ((registers[RegisterB] & mask) == 0)
		return;

	registers[RegisterC] |= IrqFlag;
	requestIrq(8);
}

uint8 CmosRtc::Read(uint8 index) {
	if (index >= RegisterCount)
		return 0xFF;

	if (index == RegisterSec || index == RegisterMin || index == RegisterHour || index == RegisterWday || index == RegisterMday || index == RegisterMon || index == RegisterYear || index == RegisterCentury) {
		if ((registers[RegisterB] & MaskNoUpdate) == 0)
			SyncClock();

		return registers[index];
	}

	switch (index) {
		case RegisterA: {
			uint8 base = static_cast<uint8>(registers[RegisterA] & ~MaskUip);

			auto now = std::chrono::system_clock::now();
			auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
			
			return static_cast<uint8>(base | (((ms % 1000) >= 997) ? MaskUip : 0));
		}

		case RegisterC: {
			uint8 status = registers[RegisterC];
			registers[RegisterC] = 0;
			return status;
		}

		case RegisterD:
			return 0x80;

		default:
			return registers[index];
	}
}

void CmosRtc::Write(uint8 index, uint8 value) {
	if (index >= RegisterCount)
		return;

	switch (index) {
		case RegisterA:
			registers[index] = static_cast<uint8>(value & ~MaskUip);
			break;

		case RegisterC:
		case RegisterD:
			break;

		case RegisterB:
			registers[index] = value;
			break;

		default:
			registers[index] = value;
			registersDirty = true;
			break;
	}
}

void CmosRtc::SyncClock() {
	std::tm tm = GetTime();
	bool binary = (registers[RegisterB] & MaskBinary) != 0;
	bool mode24 = (registers[RegisterB] & Mask24Hour) != 0;

	registers[RegisterSec] = Encode(tm.tm_sec, binary);
	registers[RegisterMin] = Encode(tm.tm_min, binary);

	if (mode24) {
		registers[RegisterHour] = Encode(tm.tm_hour, binary);
	}
	else {
		int hour = tm.tm_hour % 12;
		if (hour == 0)
			hour = 12;

		uint8 rawHour = Encode(hour, binary);
		if (tm.tm_hour >= 12)
			rawHour |= 0x80;

		registers[RegisterHour] = rawHour;
	}

	registers[RegisterWday] = Encode(tm.tm_wday + 1, binary);
	registers[RegisterMday] = Encode(tm.tm_mday, binary);
	registers[RegisterMon] = Encode(tm.tm_mon + 1, binary);

	int year = tm.tm_year + 1900;
	registers[RegisterYear] = Encode(year % 100, binary);
	registers[RegisterCentury] = Encode(year / 100, binary);
}

std::tm CmosRtc::GetTime() {
	std::time_t now = std::time(nullptr);
	std::tm result{};

	localtime_s(&result, &now);

	return result;
}

uint8 CmosRtc::Encode(int val, bool binary) {
	return binary ? static_cast<uint8>(val) : static_cast<uint8>(((val / 10) << 4) | (val % 10));
}

int CmosRtc::Decode(uint8 val, bool binary) {
	return binary ? val : (((val >> 4) * 10) + (val & 0x0F));
}