#pragma once

#include "CmosRtc.h"
#include "DmaController.h"
#include "FloppyController.h"
#include "GuestMemory.h"
#include "IdeController.h"
#include "IsaPnpController.h"
#include "Kbc8042.h"
#include "Pic8259.h"
#include "Pit8254.h"
#include "VgaDevice.h"
#include "utils.h"

#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <unordered_map>
#include <unordered_set>

class IoPortBus {
	public:
		std::function<void()> cpuResetRequested;
		std::function<void(bool)> a20Changed;

		IoPortBus();
		~IoPortBus();

		void SetA20ChangedCallback(std::function<void(bool)> callback) {
			a20Changed = std::move(callback);
		}

		VgaDevice& GetVga() { return vga; }
		const VgaDevice& GetVga() const { return vga; }

		bool IsA20Enabled() const { return keyboard.IsA20Enabled() || (port92 & 0x02) != 0; }

		uint32 Read(uint16 port, int size);
		void Write(uint16 port, uint32 value, int size);

		void InjectScanCode(uint8 scanCode);
		void QueueScanCode(uint8 scanCode);
		void QueueMouse(int dx, int dy, bool left, bool right, bool middle);

		void AttachGuestMemory(std::function<uint8(uint64)> read, std::function<void(uint64, uint8)> write);
		void RequestInterrupt(int irq);

		bool PendingInterrupt() const { return pic.HasPendingInterrupt(); }
		bool GetPendingInterrupt(uint8& vector) { return pic.PendingInterrupt(vector); }

		void UpdateDevices();
		void Dispose();

	private:
		Pic8259 pic;
		Pit8254 pit;
		CmosRtc cmos;
		Kbc8042 keyboard;
		VgaDevice vga;
		IdeController ide;
		FloppyController fdc;
		IsaPnpController pnp;
		DmaController dma;

		std::mutex scanCodeMutex;
		std::queue<uint8> pendingScanCodes;

		std::mutex mouseMutex;

		static constexpr uint16
			DebugPort = 0x00E9,
			TestRegisterPort = 0x00ED,
			PciAddressPort = 0xCF8,
			PciDataPortStart = 0xCFC,
			PciDataPortEnd = 0xCFF,
			BusMasterBase = 0xFFA0
		;

		int
			mouseDeltaX = 0,
			mouseDeltaY = 0
		;

		bool
			mouseLeft = false,
			mouseRight = false,
			mouseMiddle = false,
			sentLeft = false,
			sentRight = false,
			sentMiddle = false,
			lastA20 = true,
			refreshToggle = false,
			disposed = false
		;

		uint32
			testRegister = 0,
			pciConfigAddress = 0
		;

		uint8
			port92 = 0x00,
			port61 = 0,
			elcrMaster = 0,
			elcrSlave = 0
		;

		std::function<uint8(uint64)> memoryReader;
		std::function<void(uint64, uint8)> memoryWriter;

		std::unordered_map<uint32, uint32> pciConfigRegisters;
		std::unordered_set<uint32> pciDevices;

		void UpdateA20();
		static constexpr uint32 DeviceKey(uint8 bus, uint8 device, uint8 function);
		void InitPciDevices();
		void AddPciDevice(uint8 bus, uint8 device, uint8 function);
		void SetPciReg(uint8 bus, uint8 device, uint8 function, uint8 reg, uint32 value);
		uint32 GetPciReg(uint8 bus, uint8 device, uint8 function, uint8 reg) const;
		bool PciConfigEnabled() const;
		uint32 ReadPciConfigDword() const;
		void WritePciConfigDword(uint32 value, uint32 byteMask);

		uint8 Read(uint16 port);
		void Write(uint16 port, uint8 value);
		void FlushMouse();

		uint16 GetIdeMasterBase() const;
		static std::optional<std::string> FindFile(const std::string& name);
		static std::string FindPath(const std::string& name);
		static uint32 GetMask(int size);
		static void ValidateSize(int size);
};