#include "DmaController.h"

int DmaController::Transfer(int channel, std::span<uint8> buffer, bool device, bool& count) {
	count = false;

	if (channel < 0 || channel > 3 || !ReadMemory || !WriteMemory)
		return 0;

	uint8 bit = static_cast<uint8>(1 << channel);
	if ((master.command & Disable) != 0 || (master.mask & bit) != 0)
		return 0;

	uint8 mode = master.mode[channel];
	uint64 page = static_cast<uint64>(registers[PageRegisters[channel]]) << 16;

	int length = static_cast<int>(buffer.size());
	int done = 0;

	while (done < length) {
		uint64 addr = page | master.currentAddress[channel];

		if (device)
			WriteMemory(addr, buffer[done]);
		else
			buffer[done] = ReadMemory(addr);

		done++;
		master.currentAddress[channel] = static_cast<uint16>(master.currentAddress[channel] + (((mode & MaskDec) != 0) ? -1 : 1));

		if (master.currentCount[channel] == 0) {
			count = true;
			master.status |= bit;

			if ((mode & AutoInit) != 0) {
				master.currentAddress[channel] = master.baseAddress[channel];
				master.currentCount[channel] = master.baseCount[channel];
			}
			else {
				master.currentCount[channel] = 0xFFFF;
				master.mask |= bit;
			}

			break;
		}

		master.currentCount[channel]--;
	}

	return done;
}

uint8 DmaController::Read(uint16 port) {
	if (port <= 0x0F)
		return master.Read(port);

	if (port >= 0x80 && port <= 0x8F)
		return registers[port & 0x0F];

	if (port >= 0xC0 && port <= 0xDF)
		return ((port & 1) == 0) ? slave.Read((port - 0xC0) >> 1) : 0xFF;

	return 0xFF;
}

void DmaController::Write(uint16 port, uint8 value) {
	if (port <= 0x0F) {
		master.Write(port, value);
	}
	else if (port >= 0x80 && port <= 0x8F) {
		registers[port & 0x0F] = value;
	}
	else if (port >= 0xC0 && port <= 0xDF && (port & 1) == 0) {
		slave.Write((port - 0xC0) >> 1, value);
	}
}