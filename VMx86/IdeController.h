#pragma once

#include "utils.h"

#include <array>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class IdeController {
	public:
		IdeController(std::function<void(int)> requestIrq, const std::optional<std::string>& diskPath, const std::optional<std::string>& cdromPath);
		~IdeController();

		void Dispose();

		uint8 ReadPrimaryRegister(uint16 port);
		void WritePrimaryRegister(uint16 port, uint8 value);
		uint32 ReadPrimaryData(int size);
		void WritePrimaryData(uint32 value, int size);

		uint8 ReadSecondaryRegister(uint16 port);
		void WriteSecondaryRegister(uint16 port, uint8 value);
		uint32 ReadSecondaryData(int size);
		void WriteSecondaryData(uint32 value, int size);

		uint8 ReadBusMaster(int offset) const;
		void WriteBusMaster(int offset, uint8 value);

	private:
		static constexpr int
			SectorSize = 512,
			CdSectorSize = 2048,
			PacketSize = 12,
			SecondaryBufferSize = 65536,
			DrqSectors = 16,
			PriIrq = 14,
			SecIrq = 15
		;

		static constexpr uint16
			PriDataPort = 0x1F0,
			PriCtrlPort = 0x3F6,
			SecDataPort = 0x170,
			SecCtrlPort = 0x376
		;

		static constexpr uint8
			StatusBusy = 0x80,
			StatusReady = 0x40,
			StatusSeekOk = 0x10,
			StatusDrq = 0x08,
			StatusErr = 0x01,
			ErrAbort = 0x04,
			ErrIdNotFound = 0x10,
			Idle = StatusReady | StatusSeekOk
		;

		static constexpr int64 DefaultDiskBytes = 256LL * 1024 * 1024;

		enum class Transfer {
			None,
			Read,
			Write,
			Packet,
			AtapiRead
		};

		std::function<void(int)> requestIrq;
		std::unique_ptr<std::fstream> disk;
		std::unique_ptr<std::fstream> cdrom;
		std::array<uint8, 16> busMaster{};

		uint8 
			primaryError = 0x01,
			primaryFeatures = 0,
			primarySectorCount = 1,
			primarySectorNumber = 1,
			primaryCylinderLow = 0,
			primaryCylinderHigh = 0,
			primaryDriveHead = 0xA0,
			primaryStatus = Idle,
			primaryControl = 0,
			secondaryError = 0x01,
			secondaryFeatures = 0,
			secondarySectorCount = 1,
			secondarySectorNumber = 1,
			secondaryCylinderLow = 0x14,
			secondaryCylinderHigh = 0xEB,
			secondaryDriveHead = 0xA0,
			secondaryStatus = Idle,
			secondaryControl = 0
		;


		int 
			primaryHeads = 16,
			primarySectorsPerTrack = 63,
			primaryBufferPosition = 0,
			primarySectorsRemaining = 0,
			secondaryBufferPosition = 0,
			secondaryBytesRemaining = 0,
			sectorsRemaining = 0,
			packetPosition = 0,
			defaultCylinders = 0
		;


		bool
			primaryIdentifyPending = false,
			primaryResetting = false,
			secondaryResetting = false,
			secondaryIdentifyPending = false
		;

		int64
			totalSectors = 0,
			totalCdSectors = 0,
			primaryLba = 0,
			readLba = 0
		;

		Transfer primaryTransfer = Transfer::None;
		Transfer secondaryTransfer = Transfer::None;

		std::array<uint8, SectorSize> primaryBuf{};
		std::vector<uint8> secondaryBuf = std::vector<uint8>(SecondaryBufferSize, 0);
		std::array<uint8, PacketSize> packet{};


		void WritePrimaryControl(uint8 value);
		void ResetPrimary();
		void RequestPrimaryIrq();
		void ExecutePrimaryCmd(uint8 cmd);
		bool ResolvePrimary(int64& lba, int& count);
		void ReadPrimarySector();
		void FinishReadPrimary();
		void FinishWritePrimary();
		void IdentifyPrimary();
		void AbortPrimaryCmd(uint8 err);
		void CompletePrimaryCmd();

		void WriteSecondaryControl(uint8 value);
		void ResetSecondary();
		void RequestSecondaryIrq();
		void ExecuteSecondaryCmd(uint8 cmd);
		void IdentifySecondary();
		void ExecuteAtapiPacket();
		void LoadNextBlock();
		void StartAtapiTransfer(int bytes);
		void CompleteAtapiCmd();
		void FinishReadSecondary();
		void AbortSecondaryCmd(uint8 err);

		static void SetCdAddress(std::vector<uint8>& buf, int offset, int64 lba, bool msf);
		static void SetAtaStr(std::vector<uint16>& words, int start, int wordCount, const std::string& text);
		static void SetAscii(std::vector<uint8>& buf, int start, int len, const std::string& text);
};