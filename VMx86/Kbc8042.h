#pragma once

#include "utils.h"

#include <functional>
#include <queue>

class Kbc8042 {
	public:
		std::function<void()> ResetRequested;

		Kbc8042(std::function<void(int)> requestIrq);

		bool IsA20Enabled() const { return (outputPort & 0x02) != 0; }
		bool CanAcceptKeyboard() const { return outputBuffer.empty(); }

		uint8 Read(uint16 port);
		void Write(uint16 port, uint8 value);

		void InjectScanCode(uint8 scanCode);
		bool InjectMousePacket(int dx, int dy, bool left = false, bool right = false, bool middle = false);

	private:
		enum class Source : uint8 {
			System,
			Keyboard,
			Mouse
		};

		enum class Expecting : uint8 {
			None,
			CommandByte,
			OutputPort,
			KeyboardOutput,
			AuxOutput,
			AuxCommand,
			MouseArgument,
			LedValue,
			ScanCodeSet,
			TypematicValue
		};

		struct OutputByte {
			uint8 value;
			Source source;
		};

		static constexpr uint16
			DataPort = 0x60,
			StatusPort = 0x64
		;

		static constexpr uint8
			StatusOutputFull = 0x01,
			StatusSystemFlag = 0x04,
			StatusCommand = 0x08,
			StatusUnlocked = 0x10,
			StatusAuxData = 0x20
		;

		std::function<void(int)> requestIrq;
		std::queue<OutputByte> outputBuffer;

		Expecting expecting = Expecting::None;

		uint8
			commandByte = 0x01,
			outputPort = 0x03,
			lastOutput = 0,
			lastScanCode = 0,
			ledState = 0,
			scanCodeSet = 2,
			typematicValue = 0x2B
		;

		bool
			systemFlag = false,
			lastWriteWasCommand = false,
			scanningEnabled = true,
			mouseStreamingEnabled = false
		;

		bool IsKeyboardEnabled() const { return (commandByte & 0x10) == 0; }
		bool IsMouseEnabled() const { return (commandByte & 0x20) == 0; }
		bool IsKeyboardIrqEnabled() const { return (commandByte & 0x01) != 0; }
		bool IsMouseIrqEnabled() const { return (commandByte & 0x02) != 0; }

		uint8 ReadStatus();
		uint8 ReadData();
		void WriteCommand(uint8 command);
		void WriteData(uint8 value);

		void HandleKeyboardCommand(uint8 command);
		void HandleMouseCommand(uint8 command);

		void Enqueue(uint8 value, Source source);
		void TriggerIrq(Source source);
		void TriggerReset();
};