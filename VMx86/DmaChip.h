#pragma once

#include "utils.h"

#include <array>

struct DmaChip {
	std::array<uint16, 4>
		baseAddress{},
		baseCount{},
		currentAddress{},
		currentCount{}
	;

	std::array<uint8, 4> mode{};

	uint8
		command = 0,
		status = 0,
		request = 0,
		temp = 0,
		mask = 0x0F
	;

	bool flipFlop = false;

	void Clear();
	uint8 Read(int index);
	void Write(int index, uint8 value);

	private:
		uint16 WriteByte(uint16 oldVal, uint8 value) const;
};