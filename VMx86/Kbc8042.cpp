#include "Kbc8042.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

Kbc8042::Kbc8042(std::function<void(int)> requestIrq): requestIrq(std::move(requestIrq))
{
	if (!this->requestIrq)
		throw std::invalid_argument("[Kbc8042] RequestIrq can not be null.");
}

uint8 Kbc8042::Read(uint16 port) {
	switch (port) {
		case DataPort:
			return ReadData();

		case StatusPort:
			return ReadStatus();

		default:
			throw std::out_of_range("[Kbc8042] Unsupported read port: " + std::to_string(port));
	}
}

void Kbc8042::Write(uint16 port, uint8 value) {
	switch (port) {
		case DataPort:
			lastWriteWasCommand = false;
			WriteData(value);
			break;

		case StatusPort:
			lastWriteWasCommand = true;
			WriteCommand(value);
			break;

		default:
			throw std::out_of_range("[Kbc8042] Unsupported write port: " + std::to_string(port));
	}
}

void Kbc8042::InjectScanCode(uint8 scanCode) {
	if (!IsKeyboardEnabled())
		return;

	scanningEnabled = true;
	lastScanCode = scanCode;
	Enqueue(scanCode, Source::Keyboard);
}

bool Kbc8042::InjectMousePacket(int dx, int dy, bool left, bool right, bool middle) {
	if (!IsMouseEnabled() || !mouseStreamingEnabled)
		return false;

	uint8 header = 0x08;
	if (left)
		header |= 0x01;

	if (right)
		header |= 0x02;

	if (middle)
		header |= 0x04;

	if (dx < -128 || dx > 127)
		header |= 0x40;

	if (dy < -128 || dy > 127)
		header |= 0x80;

	const int cDx = std::clamp(dx, -128, 127);
	const int cDy = std::clamp(dy, -128, 127);

	if (cDx < 0)
		header |= 0x10;

	if (cDy < 0)
		header |= 0x20;

	Enqueue(header, Source::Mouse);
	Enqueue(static_cast<uint8>(cDx & 0xFF), Source::Mouse);
	Enqueue(static_cast<uint8>(cDy & 0xFF), Source::Mouse);
	return true;
}

uint8 Kbc8042::ReadStatus() {
	uint8 status = StatusUnlocked;

	if (!outputBuffer.empty()) {
		status |= StatusOutputFull;
		if (outputBuffer.front().source == Source::Mouse)
			status |= StatusAuxData;
	}

	if (systemFlag || (commandByte & 0x04) != 0)
		status |= StatusSystemFlag;

	if (lastWriteWasCommand)
		status |= StatusCommand;

	return status;
}

uint8 Kbc8042::ReadData() {
	if (outputBuffer.empty())
		return lastOutput;

	const OutputByte front = outputBuffer.front();
	outputBuffer.pop();
	lastOutput = front.value;

	if (!outputBuffer.empty())
		TriggerIrq(outputBuffer.front().source);

	return lastOutput;
}

void Kbc8042::WriteCommand(uint8 command) {
	if (command == 0x20) {
		Enqueue(commandByte, Source::System);
		return;
	}

	if (command >= 0x21 && command <= 0x3F) {
		Enqueue(0x00, Source::System);
		return;
	}

	if (command >= 0x60 && command <= 0x7F) {
		expecting = Expecting::CommandByte;
		return;
	}

	if (command >= 0xF0) {
		if ((command & 0x01) == 0)
			TriggerReset();

		return;
	}

	switch (command) {
		case 0xA7:
			commandByte |= 0x20;
			break;

		case 0xA8:
			commandByte &= static_cast<uint8>(~0x20);
			break;

		case 0xA9:
			Enqueue(0x00, Source::System);
			break;

		case 0xAA:
			systemFlag = true;
			outputBuffer = {};
			Enqueue(0x55, Source::System);
			break;

		case 0xAB:
			Enqueue(0x00, Source::System);
			break;

		case 0xAD:
			commandByte |= 0x10;
			break;

		case 0xAE:
			commandByte &= static_cast<uint8>(~0x10);
			break;

		case 0xC0:
			Enqueue(0x80, Source::System);
			break;

		case 0xD0:
			Enqueue(outputPort, Source::System);
			break;

		case 0xD1:
			expecting = Expecting::OutputPort;
			break;

		case 0xD2:
			expecting = Expecting::KeyboardOutput;
			break;

		case 0xD3:
			expecting = Expecting::AuxOutput;
			break;

		case 0xD4:
			expecting = Expecting::AuxCommand;
			break;

		case 0xDD:
			outputPort &= static_cast<uint8>(~0x02);
			break;

		case 0xDF:
			outputPort |= 0x02;
			break;

		case 0xE0:
			Enqueue(0x00, Source::System);
			break;

		default:
			break;
	}
}

void Kbc8042::WriteData(uint8 value) {
	const Expecting current = expecting;
	expecting = Expecting::None;

	switch (current) {
		case Expecting::CommandByte:
			commandByte = value;
			return;

		case Expecting::OutputPort:
			outputPort = value;
			if ((value & 0x01) == 0)
				TriggerReset();
			return;

		case Expecting::KeyboardOutput:
			Enqueue(value, Source::Keyboard);
			return;

		case Expecting::AuxCommand:
			HandleMouseCommand(value);
			return;

		case Expecting::AuxOutput:
			Enqueue(0xFA, Source::System);
			Enqueue(value, Source::Mouse);
			return;

		case Expecting::MouseArgument:
			return;

		case Expecting::LedValue:
			ledState = static_cast<uint8>(value & 0x07);
			Enqueue(0xFA, Source::Keyboard);
			return;

		case Expecting::ScanCodeSet:
			if (value == 0) {
				Enqueue(0xFA, Source::Keyboard);
				Enqueue(scanCodeSet, Source::Keyboard);
			}
			else if (value <= 3) {
				scanCodeSet = value;
				Enqueue(0xFA, Source::Keyboard);
			}
			else {
				Enqueue(0xFE, Source::Keyboard);
			}
			return;

		case Expecting::TypematicValue:
			typematicValue = value;
			Enqueue(0xFA, Source::Keyboard);
			return;

		case Expecting::None:
			HandleKeyboardCommand(value);
			return;
		}
}

void Kbc8042::HandleMouseCommand(uint8 command) {
	Enqueue(0xFA, Source::Mouse);

	if (expecting == Expecting::MouseArgument) {
		expecting = Expecting::None;
		return;
	}

	switch (command) {
		case 0xFF:
			mouseStreamingEnabled = false;
			Enqueue(0xAA, Source::Mouse);
			Enqueue(0x00, Source::Mouse);
			break;

		case 0xF4:
			mouseStreamingEnabled = true;
			break;

		case 0xF5:
		case 0xF6:
			mouseStreamingEnabled = false;
			break;

		case 0xF2:
			Enqueue(0x00, Source::Mouse);
			break;

		case 0xE9:
			Enqueue(0x00, Source::Mouse);
			Enqueue(0x02, Source::Mouse);
			Enqueue(0x64, Source::Mouse);
			break;

		case 0xF3:
		case 0xE8:
			expecting = Expecting::MouseArgument;
			break;

		default:
			break;
	}
}

void Kbc8042::HandleKeyboardCommand(uint8 command) {
	switch (command) {
		case 0xFF:
			scanningEnabled = true;
			scanCodeSet = 2;
			Enqueue(0xFA, Source::Keyboard);
			Enqueue(0xAA, Source::Keyboard);
			break;

		case 0xF2:
			Enqueue(0xFA, Source::Keyboard);
			Enqueue(0xAB, Source::Keyboard);
			Enqueue(0x83, Source::Keyboard);
			break;

		case 0xF4:
			scanningEnabled = true;
			Enqueue(0xFA, Source::Keyboard);
			break;

		case 0xF5:
		case 0xF6:
			scanCodeSet = 2;
			typematicValue = 0x2B;
			ledState = 0;
			scanningEnabled = (command == 0xF6);
			Enqueue(0xFA, Source::Keyboard);
			break;

		case 0xED:
			expecting = Expecting::LedValue;
			Enqueue(0xFA, Source::Keyboard);
			break;

		case 0xF0:
			expecting = Expecting::ScanCodeSet;
			Enqueue(0xFA, Source::Keyboard);
			break;

		case 0xF3:
			expecting = Expecting::TypematicValue;
			Enqueue(0xFA, Source::Keyboard);
			break;

		case 0xEE:
			Enqueue(0xEE, Source::Keyboard);
			break;

		case 0xFE:
			Enqueue(lastScanCode, Source::Keyboard);
			break;

		default:
			Enqueue(0xFE, Source::Keyboard);
			break;
	}
}

void Kbc8042::Enqueue(uint8 value, Source source) {
	outputBuffer.push(OutputByte{ value, source });
	if (outputBuffer.size() == 1)
		TriggerIrq(source);
}

void Kbc8042::TriggerIrq(Source source) {
	if (source == Source::Keyboard && IsKeyboardIrqEnabled()) {
		requestIrq(1);
	}
	else if (source == Source::Mouse && IsMouseIrqEnabled() && IsMouseEnabled()) {
		requestIrq(12);
	}
}

void Kbc8042::TriggerReset() {
	if (ResetRequested)
		ResetRequested();
}