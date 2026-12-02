#include "Pit8254.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

Pit8254::Pit8254(std::function<void(int)> irqCallback): irqCallback(std::move(irqCallback))
{
	if (!this->irqCallback)
		throw std::invalid_argument("[PIT] IrqCallback cannot be null.");
}

bool Pit8254::GetChannel2Output() {
	Advance();
	return GetOutput(channels[2]);
}

bool Pit8254::GetRefreshBit() {
	Advance();
	return (static_cast<int64>(totalCycles / 18.0) & 1) != 0;
}

void Pit8254::SetChannel2Gate(bool gate) {
	Advance();
	Channel& ch = channels[2];
	if (gate && !ch.Gate && (ch.Mode == 1 || ch.Mode == 2 || ch.Mode == 3 || ch.Mode == 5)) {
		ch.Elapsed = 0.0;
		ch.FiredPeriods = 0;
	}
	ch.Gate = gate;
}

uint8 Pit8254::Read(uint16 port) {
	int index = static_cast<int>(port) - static_cast<int>(BasePort);
	if (index < 0 || index > MaxOffset)
		return 0xFF;

	Advance();
	Channel& ch = channels[index];

	uint16 value = (ch.Latched || (ch.AccessMode == 3 && ch.ReadingHighByte)) ? ch.LatchValue : GetCount(ch);
	uint8 result = 0;

	switch (ch.AccessMode) {
		case 1:
			result = static_cast<uint8>(value);
			ch.Latched = false;
			break;

		case 2:
			result = static_cast<uint8>(value >> 8);
			ch.Latched = false;
			break;

		default:
			if (!ch.ReadingHighByte) {
				ch.LatchValue = value;
				result = static_cast<uint8>(value);
				ch.ReadingHighByte = true;
			}
			else {
				result = static_cast<uint8>(value >> 8);
				ch.ReadingHighByte = false;
				ch.Latched = false;
			}
			break;
		}

	return result;
}

void Pit8254::Write(uint16 port, uint8 value) {
	if (port == ControlPort) {
		WriteControl(value);
		return;
	}

	int index = static_cast<int>(port) - static_cast<int>(BasePort);
	if (index < 0 || index > MaxOffset)
		return;

	Advance();
	Channel& ch = channels[index];

	switch (ch.AccessMode) {
		case 1:
			LoadCount(ch, value);
			break;

		case 2:
			LoadCount(ch, static_cast<int>(value) << 8);
			break;

		default:
			if (!ch.WritingHighByte) {
				ch.WriteLow = value;
				ch.WritingHighByte = true;
			}
			else {
				ch.WritingHighByte = false;
				LoadCount(ch, (static_cast<int>(value) << 8) | ch.WriteLow);
			}
			break;
	}
}

void Pit8254::Update() {
	Advance();

	Channel& ch0 = channels[0];
	if (!ch0.Loaded)
		return;

	switch (ch0.Mode) {
		case 2:
		case 3: {
			int64 periods = static_cast<int64>(ch0.Elapsed / ch0.Reload);
			if (periods > ch0.FiredPeriods) {
				int64 delta = periods - ch0.FiredPeriods;
				ch0.FiredPeriods = periods;
				for (int64 i = 0; i < delta; i++)
					irqCallback(0);
			}
			break;
		}

		default:
			if (ch0.FiredPeriods == 0 && ch0.Elapsed >= ch0.Reload) {
				ch0.FiredPeriods = 1;
				irqCallback(0);
			}
			break;
	}
}

void Pit8254::WriteControl(uint8 value) {
	int chIdx = value >> 6;

	if (chIdx == 3) {
		if ((value & 0x20) == 0)
			for (int i = 0; i < 3; i++)
				if ((value & (2 << i)) != 0)
					LatchCounter(channels[i]);

		return;
	}

	Channel& ch = channels[chIdx];
	int rw = (value >> 4) & 3;
	if (rw == 0) {
		LatchCounter(ch);
		return;
	}

	Advance();
	ch.AccessMode = rw;
	ch.Mode = (value >> 1) & 7;
	if (ch.Mode > 5)
		ch.Mode &= 3;

	ch.WritingHighByte = false;
	ch.ReadingHighByte = false;
	ch.Latched = false;
	ch.Loaded = false;
	ch.Elapsed = 0.0;
	ch.FiredPeriods = 0;
}

void Pit8254::LatchCounter(Channel& ch) {
	if (ch.Latched)
		return;

	Advance();
	ch.LatchValue = GetCount(ch);
	ch.Latched = true;
}

void Pit8254::LoadCount(Channel& ch, int value) {
	ch.Reload = (value == 0) ? 0x10000 : value;
	ch.Elapsed = 0.0;
	ch.FiredPeriods = 0;
	ch.Loaded = true;
}

void Pit8254::Advance() {
	auto now = std::chrono::steady_clock::now();
	std::chrono::duration<double> elapsed = now - lastTime;
	lastTime = now;

	double seconds = elapsed.count();
	if (seconds <= 0.0)
		return;

	double delta = seconds * Freq;
	totalCycles += delta;

	for (Channel& ch : channels)
		if (ch.Loaded && ch.Gate)
			ch.Elapsed += delta;
}

uint16 Pit8254::GetCount(const Channel& ch) {
	int reload = ch.Reload;
	int64 n = 0;

	switch (ch.Mode) {
		case 2:
			n = reload - (static_cast<int64>(ch.Elapsed) % reload);
			if (n == reload)
				n = 0;
			break;

		case 3: {
			int half = std::max(1, reload / 2);
			n = reload - 2 * (static_cast<int64>(ch.Elapsed) % half);
			if (n >= reload)
				n = 0;
			break;
		}

		default:
			n = reload - static_cast<int64>(ch.Elapsed);
			n = ((n % 0x10000) + 0x10000) % 0x10000;
			break;
	}

	return static_cast<uint16>(n);
}

bool Pit8254::GetOutput(const Channel& ch) {
	if (!ch.Loaded)
		return ch.Mode != 0;

	int reload = ch.Reload;

	switch (ch.Mode) {
		case 0:
			return ch.Elapsed >= reload;

		case 2:
			if (!ch.Gate)
				return true;
			return reload <= 1 || (static_cast<int64>(ch.Elapsed) % reload) < reload - 1;

		case 3:
			if (!ch.Gate)
				return true;
			return (static_cast<int64>(ch.Elapsed) % reload) < (reload + 1) / 2;

		default:
			return true;
	}
}