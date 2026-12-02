#pragma once

#include "utils.h"

#include <span>

struct DecodedInstruction {
	int Length = 0;
	int Bits = 0;
	bool TwoByte = false;
	uint8 Opcode = 0;
	uint8 Opcode2 = 0;
	bool Modrm = false;
	int Reg = 0;
};

class X86Decoder {
	public:
		static bool Decode(const uint8* code, int count, bool default32, DecodedInstruction& result);
		static bool Decode(std::span<const uint8> code, bool default32, DecodedInstruction& result);

	private:
		static int RmLength(std::span<const uint8> code, int pos, int count, bool address32);
		static void Op1(uint8 op, int immz, bool address32, bool& modrm, int& imm, int& moffs);
		static void Op2(uint8 op, int immz, bool& modrm, int& imm);
};