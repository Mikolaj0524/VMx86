#pragma once

#include "utils.h"

#include <array>
#include <chrono>
#include <functional>

class Pit8254 {
	public:
		Pit8254(std::function<void(int)> irqCallback);

		bool GetChannel2Output();
		bool GetRefreshBit();
		void SetChannel2Gate(bool gate);

		uint8 Read(uint16 port);
		void Write(uint16 port, uint8 value);
		void Update();

	private:
		static constexpr double Freq = 1193182.0;

		static constexpr uint16
			BasePort = 0x40,
			ControlPort = 0x43,
			MaxOffset = 2
		;

		struct Channel {
			int Reload = 0x10000;
			int Mode = 3;
			int AccessMode = 3;
			bool Gate = true;
			bool Loaded = true;
			double Elapsed = 0.0;
			int64 FiredPeriods = 0;
			bool WritingHighByte = false;
			bool ReadingHighByte = false;
			bool Latched = false;
			uint8 WriteLow = 0;
			uint16 LatchValue = 0;
		};
		
		double totalCycles = 0.0;

		std::array<Channel, 3> channels;
		std::function<void(int)> irqCallback;
		std::chrono::steady_clock::time_point lastTime = std::chrono::steady_clock::now();

		void WriteControl(uint8 value);
		void LatchCounter(Channel& ch);
		static void LoadCount(Channel& ch, int value);
		void Advance();
		static uint16 GetCount(const Channel& ch);
		static bool GetOutput(const Channel& ch);
};