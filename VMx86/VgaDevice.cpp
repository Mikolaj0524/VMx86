#include "VgaDevice.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>

VgaDevice::VgaDevice() {
	InitializeRegisters();
	InitializePalette();
}

int VgaDevice::GetVde() const { return crtc[0x12] | ((crtc[7] & 0x02) << 7) | ((crtc[7] & 0x40) << 3); }

int VgaDevice::GetScanlines() const { return (crtc[9] & 0x1F) + 1; }

int VgaDevice::GetHeight256() const { return (GetVde() + 1) / GetScanlines(); }

int VgaDevice::GetWidth256() const { return (crtc[1] + 1) * 8 / 2; }

int VgaDevice::GetStride256() const { return crtc[0x13] * 2; }

bool VgaDevice::IsTextMode() const { return (graphics[6] & 0x01) == 0; }

bool VgaDevice::Is256Color() const { return !IsTextMode() && (graphics[5] & 0x40) != 0; }

bool VgaDevice::IsChain4() const { return (sequencer[4] & 0x08) != 0; }

bool VgaDevice::IsMode12h() const { return !IsTextMode() && !Is256Color(); }

bool VgaDevice::IsMode13h() const { return Is256Color(); }

void VgaDevice::WriteCrtc(int index, uint8 value) { crtc[index] = value; }

int VgaDevice::GetWidth() const {
	if (IsTextMode())
		return TextColumns;

	if (IsMode12h())
		return Mode12Width;

	int width = GetWidth256();
	return width > 0 ? width : Width;
}

int VgaDevice::GetHeight() const {
	if (IsTextMode())
		return TextRows;

	if (IsMode12h())
		return Mode12Height;

	int height = GetHeight256();
	return height > 0 ? height : Height;
}

int VgaDevice::GetDisplayWidth() const { return IsTextMode() ? TextColumns : GetWidth(); }

int VgaDevice::GetDisplayHeight() const { return IsTextMode() ? TextRows : GetHeight(); }

void VgaDevice::AttachMemory(GuestMemory* memory) { guestMemory = memory; }

void VgaDevice::Reset() {
	std::fill(videoMemory.begin(), videoMemory.end(), 0);
	std::fill(dac.begin(), dac.end(), 0);

	dacReadIndex = 0;
	dacWriteIndex = 0;
	dacReadComponent = 0;
	dacWriteComponent = 0;
	dacMask = 0xFF;

	InitializeRegisters();
	InitializePalette();
	std::fill(latches.begin(), latches.end(), 0xFF);
	isDirty = true;
}

void VgaDevice::SetTextMode() {
	graphics[6] &= static_cast<uint8>(~0x01);
	sequencer[4] = 0x02;

	for (int i = 0; i < TextColumns * TextRows; i++) {
		int offset = static_cast<int>(TextMemoryStart - VideoMemoryStart) + (i * 2);
		if (offset >= 0 && offset + 1 < static_cast<int>(videoMemory.size())) {
			videoMemory[offset] = 0x20;
			videoMemory[offset + 1] = 0x07;
		}
	}
	isDirty = true;
}

uint8 VgaDevice::ReadPort(uint16 port) {
	if (!NormalizeCrtcPort(port))
		return 0xFF;

	switch (port) {
		case 0x3C0:
			return attributeIndex;

		case 0x3C1:
			return attribute[attributeIndex & 0x1F];

		case 0x3C2:
			return 0x10;

		case 0x3C4:
			return sequencerIndex;

		case 0x3C5:
			return sequencer[sequencerIndex & 0x1F];

		case 0x3C6:
			return dacMask;

		case 0x3C7:
			return static_cast<uint8>(dacReadMode ? 0x03 : 0x00);

		case 0x3C8:
			return dacWriteIndex;

		case 0x3C9:
			return ReadDacData();

		case 0x3CA:
			return 0x00;

		case 0x3CC:
			return miscOutput;

		case 0x3CE:
			return graphicsIndex;

		case 0x3CF:
			return graphics[graphicsIndex & 0x0F];

		case 0x3D4:
		case 0x3B4:
			return crtcIndex;

		case 0x3D5:
		case 0x3B5:
			return crtc[crtcIndex & 0x7F];

		case 0x3DA:
		case 0x3BA:
			return ReadInputStatus1();

		default:
			return 0xFF;
	}
}

void VgaDevice::WritePort(uint16 port, uint8 value) {
	if (!NormalizeCrtcPort(port))
		return;

	isDirty = true;
	switch (port) {
		case 0x3C0:
			if (!attributeFlipFlop)
				attributeIndex = static_cast<uint8>(value & 0x3F);
			else
				attribute[attributeIndex & 0x1F] = value;

			attributeFlipFlop = !attributeFlipFlop;
			break;

		case 0x3C2:
			miscOutput = value;
			break;

		case 0x3C4:
			sequencerIndex = value;
			break;

		case 0x3C5:
			sequencer[sequencerIndex & 0x1F] = value;
			break;

		case 0x3C6:
			dacMask = value;
			break;

		case 0x3C7:
			dacReadIndex = value;
			dacReadComponent = 0;
			dacReadMode = true;
			break;

		case 0x3C8:
			dacWriteIndex = value;
			dacWriteComponent = 0;
			dacReadMode = false;
			break;

		case 0x3C9:
			WriteDacData(value);
			break;

		case 0x3CE:
			graphicsIndex = value;
			break;

		case 0x3CF:
			graphics[graphicsIndex & 0x0F] = value;
			break;

		case 0x3D4:
		case 0x3B4:
			crtcIndex = value;
			break;

		case 0x3D5:
		case 0x3B5:
			WriteCrtc(crtcIndex & 0x7F, value);
			break;

		default:
			break;
	}
}

bool VgaDevice::NormalizeCrtcPort(uint16& port) const {
	bool mono = port >= 0x3B0 && port <= 0x3BF;
	bool color = port >= 0x3D0 && port <= 0x3DF;

	if (!mono && !color)
		return true;

	bool mode = (miscOutput & 0x01) != 0;

	if (mono && mode)
		return false;

	if (color && !mode)
		return false;

	port = static_cast<uint16>((mono ? 0x3B0 : 0x3D0) | (port & 0x0F));
	return true;
}

uint8 VgaDevice::ReadInputStatus1() {
	attributeFlipFlop = false;

	auto nowNs = std::chrono::steady_clock::now().time_since_epoch().count();
	long long ms = nowNs / 1000000LL;
	bool retrace = (ms % 17LL) >= 16LL;
	bool blank = (ms % 2LL) == 1LL;

	uint8 status = 0;
	if (retrace)
		status |= 0x09;

	if (blank)
		status |= 0x01;

	return status;
}

uint8 VgaDevice::ReadMemory(uint32 address) {
	CheckVideoAddress(address);
	uint32 offset = address - VideoMemoryStart;

	if (IsTextMode())
		return videoMemory[offset];

	if (IsMode13h() && IsChain4())
		return videoMemory[offset & 0xFFFF];

	if (offset >= 0x10000)
		return 0xFF;

	int pOffset = static_cast<int>(offset);
	for (int p = 0; p < 4; p++)
		latches[p] = videoMemory[(p * 0x10000) + pOffset];

	if ((graphics[5] & 0x08) == 0)
		return latches[graphics[4] & 0x03];

	uint8 result = 0xFF;
	for (int p = 0; p < 4; p++) {
		if (((graphics[7] >> p) & 1) == 0)
			continue;

		uint8 expected = ((graphics[2] >> p) & 1) != 0 ? 0xFF : 0x00;
		result &= static_cast<uint8>(~(latches[p] ^ expected));
	}

	return result;
}

void VgaDevice::WriteMemory(uint32 address, uint8 value) {
	CheckVideoAddress(address);
	uint32 offset = address - VideoMemoryStart;
	isDirty = true;

	if (IsTextMode()) {
		videoMemory[offset] = value;
		return;
	}

	if (IsMode13h() && IsChain4()) {
		videoMemory[offset & 0xFFFF] = value;
		return;
	}

	if (offset >= 0x10000)
		return;

	int pOffset = static_cast<int>(offset);
	int mode = graphics[5] & 0x03;
	int rotate = graphics[3] & 0x07;
	int function = (graphics[3] >> 3) & 0x03;
	uint8 setReset = graphics[0];
	uint8 enableSetReset = graphics[1];
	uint8 bitMask = graphics[8];
	uint8 mapMask = sequencer[2];

	uint8 rotated = (rotate == 0) ? value : static_cast<uint8>((value >> rotate) | (value << (8 - rotate)));
	if (mode == 3)
		bitMask &= rotated;

	for (int p = 0; p < 4; p++) {
		if ((mapMask & (1 << p)) == 0)
			continue;

		int index = (p * 0x10000) + pOffset;
		uint8 latch = latches[p];
		uint8 data;

		switch (mode) {
			case 1:
				videoMemory[index] = latch;
				continue;

			case 2:
				data = ((value >> p) & 1) != 0 ? 0xFF : 0x00;
				break;

			case 3:
				data = ((setReset >> p) & 1) != 0 ? 0xFF : 0x00;
				break;

			default:
				data = ((enableSetReset >> p) & 1) != 0 ? (((setReset >> p) & 1) != 0 ? 0xFF : 0x00) : rotated;
				break;
		}

		switch (function) {
			case 1: data &= latch; break;
			case 2: data |= latch; break;
			case 3: data ^= latch; break;
		}

		videoMemory[index] = static_cast<uint8>((data & bitMask) | (latch & ~bitMask));
	}
}

uint8 VgaDevice::GetTextCharacter(int column, int row) const {
	CheckTextCell(column, row);
	uint64 address = GetCellAddress(column, row);
	uint32 offset = static_cast<uint32>(address - VideoMemoryStart);
	return offset < videoMemory.size() ? videoMemory[offset] : 0x20;
}

uint8 VgaDevice::GetTextAttribute(int column, int row) const {
	CheckTextCell(column, row);
	uint64 address = GetCellAddress(column, row);
	uint32 offset = static_cast<uint32>(address - VideoMemoryStart) + 1;
	return offset < videoMemory.size() ? videoMemory[offset] : 0x07;
}

uint64 VgaDevice::GetCellAddress(int column, int row) const {
	int start = (crtc[0x0C] << 8) | crtc[0x0D];
	int cell = (start + row * TextColumns + column) & 0x3FFF;
	return TextMemoryStart + static_cast<uint64>(cell * 2);
}

int VgaDevice::GetStartByte() const {
	return ((crtc[0x0C] << 8) | crtc[0x0D]) & 0xFFFF;
}

int VgaDevice::GetPitch() const {
	return (crtc[0x13] != 0) ? crtc[0x13] * 2 : 80;
}

int VgaDevice::PaletteOffset(int colorIndex) const {
	int index = attribute[colorIndex & 0x0F] & 0x3F;

	if ((attribute[0x10] & 0x80) != 0)
		index = (index & 0x0F) | ((attribute[0x14] & 0x03) << 4);

	index |= (attribute[0x14] & 0x0C) << 4;
	return (index & dacMask) * 3;
}

std::vector<uint8> VgaDevice::GetFrameBufferRgb() {
	int w = GetWidth();
	int h = GetHeight();
	int bufferSize = w * h * 3;

	if (!cachedRgbBuffer.empty() && cachedVersion == version && cachedWidth == w && cachedHeight == h)
		return cachedRgbBuffer;

	if (cachedRgbBuffer.size() != static_cast<size_t>(bufferSize))
		cachedRgbBuffer.resize(bufferSize);

	std::vector<uint8>& result = cachedRgbBuffer;

	if (IsMode12h()) {
		int size = 0x10000;
		for (int y = 0; y < h; y++) {
			int rowOffset = GetStartByte() + (y * GetPitch());
			for (int x = 0; x < w; x++) {
				int byteOff = (rowOffset + (x >> 3)) & 0xFFFF;
				int bit = 7 - (x & 7);

				uint8 b0 = static_cast<uint8>((videoMemory[0 * size + byteOff] >> bit) & 1);
				uint8 b1 = static_cast<uint8>((videoMemory[1 * size + byteOff] >> bit) & 1);
				uint8 b2 = static_cast<uint8>((videoMemory[2 * size + byteOff] >> bit) & 1);
				uint8 b3 = static_cast<uint8>((videoMemory[3 * size + byteOff] >> bit) & 1);

				int clr = b0 | (b1 << 1) | (b2 << 2) | (b3 << 3);
				int paletteOffset = PaletteOffset(clr);

				int output = (y * w + x) * 3;
				result[output] = ScaleDacValue(dac[paletteOffset]);
				result[output + 1] = ScaleDacValue(dac[paletteOffset + 1]);
				result[output + 2] = ScaleDacValue(dac[paletteOffset + 2]);
			}
		}
	}
	else if (IsMode13h()) {
		if (IsChain4()) {
			for (int i = 0; i < w * h && i < static_cast<int>(videoMemory.size()); i++) {
				int paletteOffset = (videoMemory[i] & dacMask) * 3;
				int output = i * 3;

				result[output] = ScaleDacValue(dac[paletteOffset]);
				result[output + 1] = ScaleDacValue(dac[paletteOffset + 1]);
				result[output + 2] = ScaleDacValue(dac[paletteOffset + 2]);
			}
		}
		else {
			int pSize = 0x10000;
			int stride = GetStride256();
			for (int y = 0; y < h; y++) {
				int rowOffset = GetStartByte() + (y * stride);
				for (int x = 0; x < w; x++) {
					int plane = x & 3;
					int byteOff = (rowOffset + (x >> 2)) & 0xFFFF;
					int clr = videoMemory[plane * pSize + byteOff];
					int paletteOffset = (clr & dacMask) * 3;

					int output = (y * w + x) * 3;
					result[output] = ScaleDacValue(dac[paletteOffset]);
					result[output + 1] = ScaleDacValue(dac[paletteOffset + 1]);
					result[output + 2] = ScaleDacValue(dac[paletteOffset + 2]);
				}
			}
		}
	}

	cachedVersion = version;
	cachedWidth = w;
	cachedHeight = h;
	return result;
}

std::vector<uint8> VgaDevice::GetFrameBufferBgra() {
	int w = GetWidth();
	int h = GetHeight();
	int bufferSize = w * h * 4;

	if (!cachedBgraBuffer.empty() && cachedVersion == version && cachedWidth == w && cachedHeight == h)
		return cachedBgraBuffer;

	if (cachedBgraBuffer.size() != static_cast<size_t>(bufferSize))
		cachedBgraBuffer.resize(bufferSize);

	std::vector<uint8>& result = cachedBgraBuffer;

	if (IsMode12h()) {
		int pSize = 0x10000;
		for (int y = 0; y < h; y++) {
			int rowOffset = GetStartByte() + (y * GetPitch());
			for (int x = 0; x < w; x++) {
				int byteOff = (rowOffset + (x >> 3)) & 0xFFFF;
				int bit = 7 - (x & 7);

				uint8 b0 = static_cast<uint8>((videoMemory[0 * pSize + byteOff] >> bit) & 1);
				uint8 b1 = static_cast<uint8>((videoMemory[1 * pSize + byteOff] >> bit) & 1);
				uint8 b2 = static_cast<uint8>((videoMemory[2 * pSize + byteOff] >> bit) & 1);
				uint8 b3 = static_cast<uint8>((videoMemory[3 * pSize + byteOff] >> bit) & 1);

				int clr = b0 | (b1 << 1) | (b2 << 2) | (b3 << 3);
				int paletteOffset = PaletteOffset(clr);

				int output = (y * w + x) * 4;
				result[output] = ScaleDacValue(dac[paletteOffset + 2]);
				result[output + 1] = ScaleDacValue(dac[paletteOffset + 1]);
				result[output + 2] = ScaleDacValue(dac[paletteOffset]);
				result[output + 3] = 255;
			}
		}
	}
	else if (IsMode13h()) {
		if (IsChain4()) {
			for (int i = 0; i < w * h && i < static_cast<int>(videoMemory.size()); i++) {
				int paletteOffset = (videoMemory[i] & dacMask) * 3;
				int output = i * 4;

				result[output] = ScaleDacValue(dac[paletteOffset + 2]);
				result[output + 1] = ScaleDacValue(dac[paletteOffset + 1]);
				result[output + 2] = ScaleDacValue(dac[paletteOffset]);
				result[output + 3] = 255;
			}
		}
		else {
			int pSize = 0x10000;
			int stride = GetStride256();
			for (int y = 0; y < h; y++) {
				int rowOffset = GetStartByte() + (y * stride);
				for (int x = 0; x < w; x++) {
					int plane = x & 3;
					int byteOff = (rowOffset + (x >> 2)) & 0xFFFF;
					int clr = videoMemory[plane * pSize + byteOff];
					int paletteOffset = (clr & dacMask) * 3;

					int output = (y * w + x) * 4;
					result[output] = ScaleDacValue(dac[paletteOffset + 2]);
					result[output + 1] = ScaleDacValue(dac[paletteOffset + 1]);
					result[output + 2] = ScaleDacValue(dac[paletteOffset]);
					result[output + 3] = 255;
				}
			}
		}
	}

	cachedVersion = version;
	cachedWidth = w;
	cachedHeight = h;
	return result;
}

std::vector<uint8> VgaDevice::GetSignature() {
	if (isDirty) {
		version++;
		isDirty = false;
	}

	std::vector<uint8> content = IsTextMode() ? std::vector<uint8>(videoMemory.begin() + (TextMemoryStart - VideoMemoryStart), videoMemory.begin() + (TextMemoryStart - VideoMemoryStart) + 0x8000) : std::vector<uint8>{};

	int64 v = version;
	std::vector<uint8> header = {
		static_cast<uint8>(IsTextMode() ? 1 : 0),
		static_cast<uint8>(IsMode12h() ? 1 : 0),
		crtc[0x0A], crtc[0x0B], crtc[0x0C], crtc[0x0D], crtc[0x0E], crtc[0x0F], crtc[0x13], dacMask,
		static_cast<uint8>(v), static_cast<uint8>(v >> 8), static_cast<uint8>(v >> 16),
		static_cast<uint8>(v >> 24), static_cast<uint8>(v >> 32), static_cast<uint8>(v >> 40),
		attribute[0x10], attribute[0x14]
	};

	std::vector<uint8> result(header.size() + 16 + content.size() + dac.size());
	size_t destOffset = 0;

	std::memcpy(result.data() + destOffset, header.data(), header.size());
	destOffset += header.size();

	std::memcpy(result.data() + destOffset, attribute.data(), 16);
	destOffset += 16;

	if (!content.empty()) {
		std::memcpy(result.data() + destOffset, content.data(), content.size());
		destOffset += content.size();
	}

	std::memcpy(result.data() + destOffset, dac.data(), dac.size());
	return result;
}

void VgaDevice::InitializeRegisters() {
	std::fill(crtc.begin(), crtc.end(), 0);
	std::fill(sequencer.begin(), sequencer.end(), 0);
	std::fill(graphics.begin(), graphics.end(), 0);
	std::fill(attribute.begin(), attribute.end(), 0);

	miscOutput = 0x67;
	crtcIndex = sequencerIndex = graphicsIndex = attributeIndex = 0;
	attributeFlipFlop = false;
	dacReadMode = false;

	sequencer[0] = 0x03;
	sequencer[2] = 0x03;
	sequencer[4] = 0x02;
	graphics[5] = 0x10;
	graphics[6] = 0x0E;
	graphics[7] = 0x00;
	graphics[8] = 0xFF;
	crtc[0x0A] = 0x0E;
	crtc[0x0B] = 0x0F;

	for (int i = 0; i < 16; i++)
		attribute[i] = static_cast<uint8>(i);

	attribute[0x10] = 0x0C;
	attribute[0x12] = 0x0F;
}

void VgaDevice::InitializePalette() {
	static constexpr uint8 colors[16][3] = {
		{ 0, 0, 0 },{ 0, 0, 42 },{ 0, 42, 0 },{ 0, 42, 42 },
		{ 42, 0, 0 },{ 42, 0, 42 },{ 42, 21, 0 },{ 42, 42, 42 },
		{ 21, 21, 21 },{ 21, 21, 63 },{ 21, 63, 21 },{ 21, 63, 63 },
		{ 63, 21, 21 },{ 63, 21, 63 },{ 63, 63, 21 },{ 63, 63, 63 }
	};

	for (int i = 0; i < 16; i++) {
		int offset = i * 3;
		dac[offset] = colors[i][0];
		dac[offset + 1] = colors[i][1];
		dac[offset + 2] = colors[i][2];
	}

	for (int i = 16; i < 256; i++) {
		int value = i - 16;
		int offset = i * 3;
		dac[offset] = static_cast<uint8>(value % 64);
		dac[offset + 1] = static_cast<uint8>((value * 2) % 64);
		dac[offset + 2] = static_cast<uint8>((value * 3) % 64);
	}
}

uint8 VgaDevice::ReadDacData() {
	uint8 value = dac[dacReadIndex * 3 + dacReadComponent];
	dacReadComponent++;
	if (dacReadComponent >= 3) {
		dacReadComponent = 0;
		dacReadIndex++;
	}
	return value;
}

void VgaDevice::WriteDacData(uint8 value) {
	dac[dacWriteIndex * 3 + dacWriteComponent] = static_cast<uint8>(value & 0x3F);
	dacWriteComponent++;
	if (dacWriteComponent >= 3) {
		dacWriteComponent = 0;
		dacWriteIndex++;
	}
}

uint8 VgaDevice::ScaleDacValue(uint8 value) {
	return static_cast<uint8>((value * 255) / 63);
}

void VgaDevice::CheckVideoAddress(uint32 address) {
	if (address < VideoMemoryStart || address >= VideoMemoryStart + VideoMemorySize)
		throw std::out_of_range("VGA address out ouf bounds.");
}

void VgaDevice::CheckTextCell(int column, int row) {
	if (column < 0 || column >= TextColumns || row < 0 || row >= TextRows)
		throw std::out_of_range("Wrong text cell.");
}

bool VgaDevice::IsCursorVisible() const {
	if (!IsTextMode())
		return false;

	if ((crtc[0x0A] & 0x20) != 0)
		return false;

	int start = crtc[0x0A] & 0x1F;
	int end = crtc[0x0B] & 0x1F;
	return start <= end;
}

int VgaDevice::GetCursorColumn() const {
	int start = (crtc[0x0C] << 8) | crtc[0x0D];
	int cursor = (crtc[0x0E] << 8) | crtc[0x0F];
	int offset = (cursor - start) & 0x3FFF;
	return offset % TextColumns;
}

int VgaDevice::GetCursorRow() const {
	int start = (crtc[0x0C] << 8) | crtc[0x0D];
	int cursor = (crtc[0x0E] << 8) | crtc[0x0F];
	int offset = (cursor - start) & 0x3FFF;
	return offset / TextColumns;
}

int VgaDevice::GetCursorStartScanline() const {
	return crtc[0x0A] & 0x1F;
}

int VgaDevice::GetCursorEndScanline() const {
	return crtc[0x0B] & 0x1F;
}