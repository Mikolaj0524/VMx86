#pragma once

#include "utils.h"

#include <cstddef>
#include <array>
#include <chrono>
#include <ctime>
#include <functional>
#include <optional>
#include <string>

class CmosRtc {
	public:
		CmosRtc(std::function<void(int)> requestIrq, std::optional<std::string> filePath = std::nullopt);

		void Save();
		void Write(uint16 port, uint8 value);
		uint8 Read(uint16 port);
		void Update();

	private:
		static constexpr size_t RegisterCount = 128;

		static constexpr uint16 
			PortAddress = 0x70, 
			PortData = 0x71
		;

		static constexpr uint8 
			RegisterSec = 0x00,
			RegisterAlarmSec = 0x01,
			RegisterMin = 0x02,
			RegisterAlarmMin = 0x03,
			RegisterHour = 0x04,
			RegisterAlarmHour = 0x05,
			RegisterWday = 0x06,
			RegisterMday = 0x07,
			RegisterMon = 0x08,
			RegisterYear = 0x09,
			RegisterCentury = 0x32,

			RegisterA = 0x0A,
			RegisterB = 0x0B,
			RegisterC = 0x0C,
			RegisterD = 0x0D,

			IrqFlag = 0x80
		;

		static constexpr uint8
			MaskNmi = 0x80,
			MaskRegister = 0x7F,
			MaskUip = 0x80,

			MaskNoUpdate = Utils::GetMask(8),
			MaskPeriodic = Utils::GetMask(7),
			MaskAlarm = Utils::GetMask(6),
			MaskUpdate = Utils::GetMask(5),
			MaskBinary = Utils::GetMask(3),
			Mask24Hour = Utils::GetMask(2)
		;

		double
			periodicAccumulator = 0.0,
			secAccumulator = 0.0
		;

		bool
			nmiDisabled = false,
			registersDirty = false
		;

		uint8 selectedRegister = 0;
		int lastSecond = -1;

		std::array<uint8, RegisterCount> registers{};
		std::function<void(int)> requestIrq;
		std::optional<std::string> filePath;

		std::chrono::steady_clock::time_point lastTime = std::chrono::steady_clock::now();


		void InitDefaults();
		bool Load();
		void TickPeriodic(double delta, uint8 regA, uint8 regB);
		void TickClock(double delta, uint8 regB);
		void CheckAlarm(const std::tm& tm);
		void TriggerIrq(uint8 flag, uint8 mask);
		uint8 Read(uint8 index);
		void Write(uint8 index, uint8 value);
		void SyncClock();

		static std::tm GetTime();
		static uint8 Encode(int value, bool binary);
		static int Decode(uint8 value, bool binary);
};