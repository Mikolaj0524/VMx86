#include "IoPortBus.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>
#include <windows.h>

namespace fs = std::filesystem;

IoPortBus::IoPortBus() : pit([this](int irq) { RequestInterrupt(irq); }), cmos([this](int irq) { RequestInterrupt(irq); }, FindPath("cmos.bin")), keyboard([this](int irq) { RequestInterrupt(irq); }), ide([this](int irq) { RequestInterrupt(irq); }, FindFile("disk.img"), FindFile("cdrom.iso")), fdc([this](int irq) { RequestInterrupt(irq); }, dma, FindFile("floppy.img")) { 
	
	keyboard.ResetRequested = [this]() {
		if (cpuResetRequested)
			cpuResetRequested();
	};

	InitPciDevices();
}

IoPortBus::~IoPortBus() {
	Dispose();
}

void IoPortBus::UpdateA20() {
	bool now = IsA20Enabled();
	if (now == lastA20)
		return;

	lastA20 = now;
	if (a20Changed)
		a20Changed(now);
}

constexpr uint32 IoPortBus::DeviceKey(uint8 bus, uint8 device, uint8 function) {
	return (static_cast<uint32>(bus) << 16) | (static_cast<uint32>(device) << 11) | (static_cast<uint32>(function) << 8);
}

void IoPortBus::InitPciDevices() {
	// 1. Host Bridge (Intel 82439HX 430HX)
	AddPciDevice(0, 0, 0);
	SetPciReg(0, 0, 0, 0x00, 0x12508086);
	SetPciReg(0, 0, 0, 0x04, 0x00000006);
	SetPciReg(0, 0, 0, 0x08, 0x06000000);

	// 2. ISA Bridge PIIX3 (Intel 82371SB)
	AddPciDevice(0, 1, 0);
	SetPciReg(0, 1, 0, 0x00, 0x70008086);
	SetPciReg(0, 1, 0, 0x04, 0x00000007);
	SetPciReg(0, 1, 0, 0x08, 0x06010000);
	SetPciReg(0, 1, 0, 0x0C, 0x00800000);
	SetPciReg(0, 1, 0, 0x60, 0x80808080);

	// 3. IDE PIIX3
	AddPciDevice(0, 1, 1);
	SetPciReg(0, 1, 1, 0x00, 0x70108086);
	SetPciReg(0, 1, 1, 0x04, 0x00000005);
	SetPciReg(0, 1, 1, 0x08, 0x01018A00);
	SetPciReg(0, 1, 1, 0x10, 0x000001F1);
	SetPciReg(0, 1, 1, 0x14, 0x000003F5);
	SetPciReg(0, 1, 1, 0x18, 0x00000171);
	SetPciReg(0, 1, 1, 0x1C, 0x00000375);
	SetPciReg(0, 1, 1, 0x20, 0x0000FFA1);
}

void IoPortBus::AddPciDevice(uint8 bus, uint8 device, uint8 function) {
	pciDevices.insert(DeviceKey(bus, device, function));
}

void IoPortBus::SetPciReg(uint8 bus, uint8 device, uint8 function, uint8 reg, uint32 value) {
	pciConfigRegisters[DeviceKey(bus, device, function) | (reg & 0xFCU)] = value;
}

uint32 IoPortBus::GetPciReg(uint8 bus, uint8 device, uint8 function, uint8 reg) const {
	uint32 key = DeviceKey(bus, device, function);
	if (pciDevices.find(key) == pciDevices.end())
		return 0xFFFFFFFF;

	auto it = pciConfigRegisters.find(key | (reg & 0xFCU));
	return (it != pciConfigRegisters.end()) ? it->second : 0x00000000;
}

bool IoPortBus::PciConfigEnabled() const {
	return (pciConfigAddress & 0x80000000U) != 0;
}

uint32 IoPortBus::ReadPciConfigDword() const {
	if (!PciConfigEnabled())
		return 0xFFFFFFFF;

	uint8 bus = static_cast<uint8>((pciConfigAddress >> 16) & 0xFF);
	uint8 device = static_cast<uint8>((pciConfigAddress >> 11) & 0x1F);
	uint8 function = static_cast<uint8>((pciConfigAddress >> 8) & 0x7);
	uint8 reg = static_cast<uint8>(pciConfigAddress & 0xFC);

	return GetPciReg(bus, device, function, reg);
}

void IoPortBus::WritePciConfigDword(uint32 value, uint32 byteMask) {
	if (!PciConfigEnabled())
		return;

	uint8 bus = static_cast<uint8>((pciConfigAddress >> 16) & 0xFF);
	uint8 device = static_cast<uint8>((pciConfigAddress >> 11) & 0x1F);
	uint8 function = static_cast<uint8>((pciConfigAddress >> 8) & 0x7);
	uint8 reg = static_cast<uint8>(pciConfigAddress & 0xFC);

	if (pciDevices.find(DeviceKey(bus, device, function)) == pciDevices.end())
		return;

	if (reg < 0x40) {
		bool busMasterBar = (bus == 0 && device == 1 && function == 1 && reg == 0x20);

		switch (reg) {
		case 0x04:
		case 0x0C:
			byteMask &= 0x0000FFFF;
			break;

		case 0x10:
		case 0x14:
		case 0x18:
		case 0x1C:
		case 0x20:
		case 0x24:
			break;

		case 0x3C:
			byteMask &= 0x000000FF;
			break;

		default:
			if (!busMasterBar)
				return;
			break;
		}
	}

	uint32 oldValue = GetPciReg(bus, device, function, reg);
	uint32 newValue = (oldValue & ~byteMask) | (value & byteMask);

	if (bus == 0 && device == 1 && function == 1 && reg == 0x20)
		newValue = (newValue & 0x0000FFF0) | 0x00000001;

	SetPciReg(bus, device, function, reg, newValue);
}

uint32 IoPortBus::Read(uint16 port, int size) {
	ValidateSize(size);

	if (port >= PciAddressPort && port <= PciAddressPort + 3) {
		int shift = static_cast<int>(port - PciAddressPort) * 8;
		return (pciConfigAddress >> shift) & GetMask(size);
	}

	if (port >= PciDataPortStart && port <= PciDataPortEnd) {
		int shift = static_cast<int>(port - PciDataPortStart) * 8;
		return (ReadPciConfigDword() >> shift) & GetMask(size);
	}

	if (port == 0x1F0)
		return ide.ReadPrimaryData(size);

	if (port == 0x170)
		return ide.ReadSecondaryData(size);

	if (port == TestRegisterPort)
		return testRegister & GetMask(size);

	uint32 value = 0;
	for (int i = 0; i < size; i++)
		value |= static_cast<uint32>(Read(static_cast<uint16>(port + i))) << (8 * i);

	return value;
}

uint8 IoPortBus::Read(uint16 port) {
	uint16 bmBase = GetIdeMasterBase();
	if (port >= bmBase && port <= bmBase + 0x0F)
		return ide.ReadBusMaster(port - bmBase);

	switch (port) {
	case 0x40:
	case 0x41:
	case 0x42:
	case 0x43:
		return pit.Read(port);

	case 0x20:
	case 0x21:
	case 0xA0:
	case 0xA1:
		return pic.ReadPort(port);

	case 0x4D0: return elcrMaster;
	case 0x4D1: return elcrSlave;

	case 0x70:
	case 0x71:
		return cmos.Read(port);

	case 0x60:
	case 0x64:
		return keyboard.Read(port);

	case 0x61: {
		uint8 v = static_cast<uint8>(port61 & 0x0F);
		refreshToggle = !refreshToggle;
		if (refreshToggle)
			v |= 0x10;
		if (pit.GetChannel2Output())
			v |= 0x20;
		return v;
	}

	case 0x80:
		return 0x00;

	case 0x92:
		return port92;

	case 0xE1:
		return 0x00;

	case 0x3B4:
	case 0x3B5:
	case 0x3BA:
		return vga.ReadPort(port);
	}

	if (port >= 0x3C0 && port <= 0x3DF)
		return vga.ReadPort(port);

	if ((port >= 0x1F1 && port <= 0x1F7) || port == 0x3F6)
		return ide.ReadPrimaryRegister(port);

	if ((port >= 0x171 && port <= 0x177) || port == 0x376)
		return ide.ReadSecondaryRegister(port);

	if (port <= 0x0F || (port >= 0x81 && port <= 0x8F) || (port >= 0xC0 && port <= 0xDF))
		return dma.Read(port);

	if (pnp.IsReadPort(port) || port == 0x0279 || port == 0x0A79)
		return pnp.Read(port);

	if (port >= BusMasterBase && port <= BusMasterBase + 0x0F)
		return ide.ReadBusMaster(port - BusMasterBase);

	if (port >= 0x3F0 && port <= 0x3F7)
		return fdc.Read(port);

	if ((port >= 0x2F8 && port <= 0x2FF) || (port >= 0x3F8 && port <= 0x3FF) || (port >= 0x2E8 && port <= 0x2EF) || (port >= 0x3E8 && port <= 0x3EF))
		return 0xFF;

	return 0x00;
}

void IoPortBus::Write(uint16 port, uint32 value, int size) {
	ValidateSize(size);

	if (port >= PciAddressPort && port <= PciAddressPort + 3) {
		int shift = static_cast<int>(port - PciAddressPort) * 8;
		uint32 mask = GetMask(size) << shift;
		pciConfigAddress = (pciConfigAddress & ~mask) | ((value << shift) & mask);
		return;
	}

	if (port >= PciDataPortStart && port <= PciDataPortEnd) {
		int shift = static_cast<int>(port - PciDataPortStart) * 8;
		uint32 mask = GetMask(size) << shift;
		WritePciConfigDword(value << shift, mask);
		return;
	}

	if (port == 0x1F0) {
		ide.WritePrimaryData(value, size);
		return;
	}

	if (port == 0x170) {
		ide.WriteSecondaryData(value, size);
		return;
	}

	if (port == TestRegisterPort) {
		uint32 mask = GetMask(size);
		testRegister = (testRegister & ~mask) | (value & mask);
		return;
	}

	for (int i = 0; i < size; i++)
		Write(static_cast<uint16>(port + i), static_cast<uint8>(value >> (8 * i)));
}

void IoPortBus::Write(uint16 port, uint8 value) {
	uint16 bmBase = GetIdeMasterBase();
	if (port >= bmBase && port <= bmBase + 0x0F) {
		ide.WriteBusMaster(port - bmBase, value);
		return;
	}

	switch (port) {
	case 0x40:
	case 0x41:
	case 0x42:
	case 0x43:
		pit.Write(port, value);
		return;

	case 0x20:
	case 0x21:
	case 0xA0:
	case 0xA1:
		pic.WritePort(port, value);
		return;

	case 0x4D0: elcrMaster = static_cast<uint8>(value & 0xF8); return;
	case 0x4D1: elcrSlave = value; return;

	case 0x70:
	case 0x71:
		cmos.Write(port, value);
		return;

	case 0x60:
	case 0x64:
		keyboard.Write(port, value);
		UpdateA20();
		return;

	case 0x61:
		port61 = static_cast<uint8>(value & 0x0F);
		pit.SetChannel2Gate((value & 1) != 0);
		return;

	case 0x80:
		return;

	case 0x92:
		port92 = static_cast<uint8>(value & 0x02);
		UpdateA20();
		if ((value & 0x01) != 0 && cpuResetRequested)
			cpuResetRequested();
		return;

	case 0xE1:
		return;

	case DebugPort:
		return;

	case 0x3B4:
	case 0x3B5:
	case 0x3BA:
		vga.WritePort(port, value);
		return;
	}

	if (port >= 0x3C0 && port <= 0x3DF) {
		vga.WritePort(port, value);
		return;
	}

	if ((port >= 0x1F1 && port <= 0x1F7) || port == 0x3F6) {
		ide.WritePrimaryRegister(port, value);
		return;
	}

	if ((port >= 0x171 && port <= 0x177) || port == 0x376) {
		ide.WriteSecondaryRegister(port, value);
		return;
	}

	if (port <= 0x0F || (port >= 0x81 && port <= 0x8F) || (port >= 0xC0 && port <= 0xDF)) {
		dma.Write(port, value);
		return;
	}

	if (port == 0x0279 || port == 0x0A79 || pnp.IsReadPort(port)) {
		pnp.Write(port, value);
		return;
	}

	if (port >= 0x3F0 && port <= 0x3F7) {
		fdc.Write(port, value);
		return;
	}

	if (port >= BusMasterBase && port <= BusMasterBase + 0x0F) {
		ide.WriteBusMaster(port - BusMasterBase, value);
		return;
	}
}

void IoPortBus::InjectScanCode(uint8 scanCode) {
	keyboard.InjectScanCode(scanCode);
}

void IoPortBus::QueueScanCode(uint8 scanCode) {
	std::lock_guard<std::mutex> lock(scanCodeMutex);
	if (pendingScanCodes.size() < 256)
		pendingScanCodes.push(scanCode);
}

void IoPortBus::QueueMouse(int dx, int dy, bool left, bool right, bool middle) {
	std::lock_guard<std::mutex> lock(mouseMutex);
	mouseDeltaX = std::clamp(mouseDeltaX + dx, -4000, 4000);
	mouseDeltaY = std::clamp(mouseDeltaY + dy, -4000, 4000);
	mouseLeft = left;
	mouseRight = right;
	mouseMiddle = middle;
}

void IoPortBus::FlushMouse() {
	if (!keyboard.CanAcceptKeyboard())
		return;

	std::lock_guard<std::mutex> lock(mouseMutex);
	bool changed = (mouseLeft != sentLeft) || (mouseRight != sentRight) || (mouseMiddle != sentMiddle);
	if (mouseDeltaX == 0 && mouseDeltaY == 0 && !changed)
		return;

	int dx = std::clamp(mouseDeltaX, -255, 255);
	int dy = std::clamp(mouseDeltaY, -255, 255);

	if (keyboard.InjectMousePacket(dx, -dy, mouseLeft, mouseRight, mouseMiddle)) {
		mouseDeltaX -= dx;
		mouseDeltaY -= dy;
		sentLeft = mouseLeft;
		sentRight = mouseRight;
		sentMiddle = mouseMiddle;
	}
	else {
		mouseDeltaX = 0;
		mouseDeltaY = 0;
	}
}

void IoPortBus::AttachGuestMemory(std::function<uint8(uint64)> read, std::function<void(uint64, uint8)> write) {
	memoryReader = read;
	memoryWriter = write;
	dma.ReadMemory = read;
	dma.WriteMemory = write;
}

void IoPortBus::RequestInterrupt(int irq) {
	pic.RequestIrq(irq);
	if (irq == 0 && memoryReader && memoryWriter) {
		constexpr uint64 tickAddr = 0x00000046C;
		uint32 ticks = 0;
		for (int i = 0; i < 4; i++)
			ticks |= static_cast<uint32>(memoryReader(tickAddr + static_cast<uint64>(i))) << (8 * i);

		ticks++;
		for (int i = 0; i < 4; i++)
			memoryWriter(tickAddr + static_cast<uint64>(i), static_cast<uint8>(ticks >> (8 * i)));
	}
}

void IoPortBus::UpdateDevices() {
	pit.Update();
	cmos.Update();

	{
		std::lock_guard<std::mutex> lock(scanCodeMutex);
		while (!pendingScanCodes.empty()) {
			uint8 scanCode = pendingScanCodes.front();
			pendingScanCodes.pop();
			keyboard.InjectScanCode(scanCode);
		}
	}

	FlushMouse();
}

void IoPortBus::Dispose() {
	if (disposed)
		return;

	disposed = true;
	cmos.Save();
	ide.Dispose();
}

uint16 IoPortBus::GetIdeMasterBase() const {
	uint32 bar = GetPciReg(0, 1, 1, 0x20);
	uint16 baseAddr = static_cast<uint16>(bar & 0xFFF0);
	return (baseAddr != 0) ? baseAddr : 0xFFA0;
}

std::optional<std::string> IoPortBus::FindFile(const std::string& name) {
	char exePath[MAX_PATH];
	GetModuleFileNameA(nullptr, exePath, MAX_PATH);
	fs::path baseDir = fs::path(exePath).parent_path();

	std::array<fs::path, 3> candidates = { fs::current_path() / "Files" / name, baseDir / "Files" / name, baseDir / name };

	for (const auto& candidate : candidates) {
		std::error_code ec;
		if (fs::exists(candidate, ec))
			return candidate.string();
	}

	return std::nullopt;
}

std::string IoPortBus::FindPath(const std::string& name) {
	if (auto existing = FindFile(name))
		return *existing;

	char exePath[MAX_PATH];
	GetModuleFileNameA(nullptr, exePath, MAX_PATH);
	fs::path baseDir = fs::path(exePath).parent_path();
	return (baseDir / "Files" / name).string();
}

uint32 IoPortBus::GetMask(int size) {
	switch (size) {
		case 1:
			return 0x000000FF;

		case 2:
			return 0x0000FFFF;

		default:
			return 0xFFFFFFFF;
	}
}

void IoPortBus::ValidateSize(int size) {
	if (size != 1 && size != 2 && size != 4)
		throw std::out_of_range("[IO] Unsupported access size.");
}