#include "DmaChip.h"

void DmaChip::Clear() {
	command = 0;
	status = 0;
	request = 0;
	temp = 0;
	mask = 0x0F;
	flipFlop = false;
	mode.fill(0);
}

uint8 DmaChip::Read(int index) {
	if (index <= 7) {
		int ch = index >> 1;

		uint16 val = ((index & 1) == 0) ? currentAddress[ch] : currentCount[ch];
		uint8 res = flipFlop ? static_cast<uint8>(val >> 8) : static_cast<uint8>(val);

		flipFlop = !flipFlop;
		return res;
	}

	switch (index) {
		case 0x8: {
			uint8 s = status;
			status &= 0xF0;
			return s;
		}

		case 0xD:
			return temp;

		case 0xF:
			return static_cast<uint8>(0xF0 | mask);

		default:
			return 0xFF;
	}
}

void DmaChip::Write(int index, uint8 value) {
	if (index <= 7) {
		int ch = index >> 1;
		if ((index & 1) == 0) {
			baseAddress[ch] = WriteByte(baseAddress[ch], value);
			currentAddress[ch] = baseAddress[ch];
		}
		else {
			baseCount[ch] = WriteByte(baseCount[ch], value);
			currentCount[ch] = baseCount[ch];
		}

		flipFlop = !flipFlop;
		return;
	}

	switch (index) {
	case 0x8:
		command = value;
		break;

	case 0x9: {
		int ch = value & 3;
		uint8 bit = static_cast<uint8>(1 << ch);

		if ((value & 4) != 0)
			request |= bit;
		else
			request &= static_cast<uint8>(~bit);

		status = static_cast<uint8>((status & 0x0F) | (request << 4));
		break;
	}

	case 0xA: {
		int ch = value & 3;
		uint8 bit = static_cast<uint8>(1 << ch);

		if ((value & 4) != 0)
			mask |= bit;
		else
			mask &= static_cast<uint8>(~bit);
		break;
	}

	case 0xB:
		mode[value & 3] = value;
		break;

	case 0xC:
		flipFlop = false;
		break;

	case 0xD:
		Clear();
		break;

	case 0xE:
		mask = 0;
		break;

	case 0xF:
		mask = static_cast<uint8>(value & 0x0F);
		break;
	}
}

uint16 DmaChip::WriteByte(uint16 oldVal, uint8 value) const {
	return flipFlop ? static_cast<uint16>((oldVal & 0x00FF) | (static_cast<uint16>(value) << 8)) : static_cast<uint16>((oldVal & 0xFF00) | value);
}