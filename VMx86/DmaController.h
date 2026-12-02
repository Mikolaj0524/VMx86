#pragma once

#include "DmaChip.h"
#include "utils.h"

#include <array>
#include <functional>
#include <span>

class DmaController {
	public:
		std::function<uint8(uint64)> ReadMemory;
		std::function<void(uint64, uint8)> WriteMemory;

		int Transfer(int channel, std::span<uint8> buffer, bool device, bool& count);
		uint8 Read(uint16 port);
		void Write(uint16 port, uint8 value);

	private:
		static constexpr uint8
			MaskDec = Utils::GetMask(6),
			Disable = 0x04,
			AutoInit = 0x10
		;

		static constexpr int PageRegisters[4] = { 7, 3, 1, 2 };

		DmaChip master;
		DmaChip slave;
		std::array<uint8, 16> registers{};
};