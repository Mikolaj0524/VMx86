
#include "X86Decoder.h"

bool X86Decoder::Decode(const uint8* code, int count, bool default32, DecodedInstruction& result) {
	if (!code || count <= 0)
		return false;

	return Decode(std::span<const uint8>(code, static_cast<size_t>(count)), default32, result);
}

bool X86Decoder::Decode(std::span<const uint8> code, bool default32, DecodedInstruction& result) {
	result = {};
	int count = static_cast<int>(code.size()), pos = 0;
	bool opOverride = false, addrOverride = false;

	while (pos < count && pos < 15) {
		uint8 p = code[pos];
		if (p == 0x66) opOverride = true;
		else if (p == 0x67) addrOverride = true;
		else if (p != 0x26 && p != 0x2E && p != 0x36 && p != 0x3E && p != 0x64 && p != 0x65 && p != 0xF0 && p != 0xF2 && p != 0xF3) break;
		pos++;
	}

	if (pos >= count)
		return false;

	bool op32 = default32 ^ opOverride, addr32 = default32 ^ addrOverride;
	int immz = op32 ? 4 : 2;
	uint8 opcode = code[pos++], opcode2 = 0;
	bool twoByte = opcode == 0x0F, modrm = false;
	int imm = 0, moffs = 0, reg = 0;

	if (twoByte) {
		if (pos >= count)
			return false;
		opcode2 = code[pos++];
		Op2(opcode2, immz, modrm, imm);
	}
	else {
		Op1(opcode, immz, addr32, modrm, imm, moffs);
	}

	if (modrm) {
		if (pos >= count)
			return false;

		reg = (code[pos] >> 3) & 7;
		int len = RmLength(code, pos, count, addr32);
		if (len < 0)
			return false;

		pos += len;
		if (!twoByte && reg < 2 && (opcode == 0xF6 || opcode == 0xF7))
			imm = opcode == 0xF6 ? 1 : immz;
	}

	pos += imm + moffs;
	if (pos > count || pos > 15)
		return false;

	result.Length = pos;
	result.Bits = op32 ? 32 : 16;
	result.TwoByte = twoByte;
	result.Opcode = opcode;
	result.Opcode2 = opcode2;
	result.Modrm = modrm;
	result.Reg = reg;
	return true;
}

int X86Decoder::RmLength(std::span<const uint8> code, int pos, int count, bool address32) {
	uint8 m = code[pos];
	int mod = m >> 6, rm = m & 7, len = 1;

	if (mod == 3)
		return len;

	if (!address32)
		return len + (mod == 0 ? (rm == 6 ? 2 : 0) : mod == 1 ? 1 : 2);

	bool sib = rm == 4;
	if (sib && pos + 1 >= count)
		return -1;

	int base = sib ? code[pos + 1] & 7 : 0;
	len += sib;
	if (mod == 0)
		len += (rm == 5 || (sib && base == 5)) ? 4 : 0;
	else
		len += mod == 1 ? 1 : 4;

	return len;
}

void X86Decoder::Op1(uint8 op, int immz, bool addr32, bool& modrm, int& imm, int& moffs) {
	modrm = false;
	imm = moffs = 0;

	if (op < 0x40) {
		int low = op & 7;
		modrm = low < 4;
		imm = low == 4 ? 1 : low == 5 ? immz : 0;
		return;
	}

	if (op <= 0x5F)
		return;

	switch (op) {
		case 0x62: case 0x63: case 0x69: case 0x6B: case 0x80: case 0x81: case 0x82: case 0x83: case 0xC0: case 0xC1: case 0xC6: case 0xC7:
			modrm = true;
			imm = (op == 0x69 || op == 0x81 || op == 0xC7) ? immz : (op == 0x6B || op == 0x80 || op == 0x82 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6) ? 1 : 0;
			return;

		case 0x68: case 0xA9: case 0xE8: case 0xE9:
			imm = immz;
			return;

		case 0x6A: case 0xA8: case 0xCD: case 0xD4: case 0xD5: case 0xEB:
			imm = 1;
			return;

		case 0x9A: case 0xEA:
			imm = immz + 2;
			return;

		case 0xA0: case 0xA1: case 0xA2: case 0xA3:
			moffs = addr32 ? 4 : 2;
			return;

		case 0xC2: case 0xCA:
			imm = 2;
			return;

		case 0xC8:
			imm = 3;
			return;
		}

		if ((op >= 0x70 && op <= 0x7F) || (op >= 0xB0 && op <= 0xB7) || (op >= 0xE0 && op <= 0xE7)) {
			imm = 1;
			return;
		}

		if (op >= 0xB8 && op <= 0xBF) {
			imm = immz;
			return;
		}

	modrm = (op >= 0x84 && op <= 0x8F) || (op >= 0xD0 && op <= 0xD3) || (op >= 0xD8 && op <= 0xDF) || op == 0xC4 || op == 0xC5 || op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF;
}

void X86Decoder::Op2(uint8 op, int immz, bool& modrm, int& imm) {
	modrm = false;
	imm = 0;

	if (op <= 0x03 || op == 0x0D || (op >= 0x10 && op <= 0x23) || (op >= 0x28 && op <= 0x2F) || op == 0x38 || op == 0x3A) {
		modrm = true;
		imm = op == 0x3A ? 1 : 0;
		return;
	}

	if ((op >= 0x40 && op <= 0x6F) || (op >= 0x74 && op <= 0x76) || (op >= 0x7C && op <= 0x7F) || (op >= 0x90 && op <= 0x9F) || (op >= 0xB0 && op <= 0xB8) || (op >= 0xBB && op <= 0xBF) || op >= 0xD0) {
		modrm = true;
		return;
	}

	if (op >= 0x70 && op <= 0x73) {
		modrm = true;
		imm = 1;
		return;
	}

	if (op >= 0x80 && op <= 0x8F) {
		imm = immz;
		return;
	}

	switch (op) {
	case 0xA3: case 0xA5: case 0xAB: case 0xAD: case 0xAE: case 0xAF: case 0xB9: case 0xC0: case 0xC1: case 0xC3: case 0xC7:
		modrm = true;
		return;

	case 0xA4: case 0xAC: case 0xBA: case 0xC2: case 0xC4: case 0xC5: case 0xC6:
		modrm = true;
		imm = 1;
		return;
	}
}
