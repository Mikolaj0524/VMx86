#pragma once

#include "DmaController.h"
#include "utils.h"

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class FloppyController {
	public:
		FloppyController(std::function<void(int)> requestIrq, DmaController& dma, const std::optional<std::string>& filePath = std::nullopt);

		void ChangeDisk(const std::optional<std::string>& filePath);
		uint8 Read(uint16 port);
		void Write(uint16 port, uint8 value);

	private:
		static constexpr int
			SectorSize = 512,
			DmaChannel = 2,
			FloppyIrq = 6
		;

		static constexpr uint16
			DorPort = 0x3F2,
			MsrDsrPort = 0x3F4,
			DataPort = 0x3F5,
			DirCcrPort = 0x3F7
		;

		struct Format {
			int64 size;
			int tracks;
			int heads;
			int sectorsPerTrack;
		};

		static constexpr Format Formats[] = {
			{ 163840, 40, 1, 8 }, // 160 KB
			{ 184320, 40, 1, 9 }, // 180 KB
			{ 327680, 40, 2, 8 }, // 320 KB
			{ 368640, 40, 2, 9 }, // 360 KB
			{ 737280, 80, 2, 9 }, // 720 KB
			{ 1228800, 80, 2, 15 }, // 1,2 MB
			{ 1474560, 80, 2, 18 }, // 1,44 MB
			{ 1720320, 80, 2, 21 }, // DMF 1,68 MB
			{ 2949120, 80, 2, 36 }  // 2,88 MB
		};

		enum class Phase {
			Idle,
			Command,
			Result
		};

		inline static const std::string defaultPath = "Files/floppy.bin";


		std::function<void(int)> requestIrq;
		DmaController& dma;
		std::array<uint8, SectorSize> sectorBuffer{};
		std::array<uint8, 16> command{};
		std::array<uint8, 16> result{};
		std::array<uint8, 4> pcn{};

		std::string currentPath;
		fs::file_time_type lastWrite{};

		Phase phase = Phase::Idle;

		uint8
			dor = 0,
			dsr = 0,
			ccr = 0,
			pendingSt0 = 0,
			pendingPcn = 0,
			specify1 = 0xAF,
			specify2 = 0x02,
			configure1 = 0,
			configure2 = 0,
			configure3 = 0,
			perpendicular = 0
		;

		bool inReset = true,
			irqLine = false,
			diskChanged = true,
			locked = false,
			seekInterruptPending = false,
			writeProtected = false
		;

		int
			commandLength = 0,
			commandExpected = 0,
			resultLength = 0,
			resultPosition = 0,
			resetPollCount = 0,
			nextIdSector = 1,
			tracks = 0,
			heads = 0,
			sectorsPerTrack = 0
		;

		void Check();
		uint8 ReadStatus();
		void WriteDor(uint8 value);
		void EnterReset();
		void LeaveReset();
		void RequestIrq();
		uint8 ReadData();
		void WriteData(uint8 value);
		static int CmdLen(uint8 first);
		void SetResult(const std::vector<uint8>& bytes);
		void Execute();

		void DriveStatus();
		void Recalib();
		void Seek();
		void AckIrq();
		bool DriveReady(int ds);
		void FinishTransfer(int st0Flags, int head, int ds, uint8 st1, uint8 st2, int c, int h, int r, int n);
		void ReadId();
		static void AdvanceSector(int& c, int& h, int& r, bool multiTrack, int eot);
		void ReadWriteData(bool write);
		void FormatTrack();
		void ReadSector(int64 offset);
		void WriteSector(int64 offset);
};