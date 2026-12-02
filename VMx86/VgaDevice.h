#pragma once

#include "GuestMemory.h"
#include "utils.h"

#include <vector>

class VgaDevice {
	public:
		static constexpr int
			Width = 320,
			Height = 200,
			Mode12Width = 640,
			Mode12Height = 480,
			TextColumns = 80,
			TextRows = 25,
			VideoMemorySize = 0x40000,
			VisibleMemorySize = Width * Height
		;

		static constexpr uint32
			VideoMemoryStart = 0xA0000,
			TextMemoryStart = 0xB8000
		;

		VgaDevice();

		bool IsTextMode() const;
		bool Is256Color() const;
		bool IsChain4() const;
		bool IsMode12h() const;
		bool IsMode13h() const;

		int GetWidth() const;
		int GetHeight() const;
		int GetDisplayWidth() const;
		int GetDisplayHeight() const;

		void AttachMemory(GuestMemory* memory);
		void Reset();
		void SetTextMode();

		uint8 ReadPort(uint16 port);
		void WritePort(uint16 port, uint8 value);

		uint8 ReadMemory(uint32 address);
		void WriteMemory(uint32 address, uint8 value);

		uint8 GetTextCharacter(int column, int row) const;
		uint8 GetTextAttribute(int column, int row) const;

		bool IsCursorVisible() const;
		int GetCursorColumn() const;
		int GetCursorRow() const;
		int GetCursorStartScanline() const;
		int GetCursorEndScanline() const;

		std::vector<uint8> GetFrameBufferRgb();
		std::vector<uint8> GetFrameBufferBgra();
		std::vector<uint8> GetSignature();

	private:
		std::vector<uint8> videoMemory = std::vector<uint8>(VideoMemorySize, 0);
		std::vector<uint8> dac = std::vector<uint8>(256 * 3, 0);
		std::vector<uint8> crtc = std::vector<uint8>(0x80, 0);
		std::vector<uint8> sequencer = std::vector<uint8>(0x20, 0);
		std::vector<uint8> graphics = std::vector<uint8>(16, 0);
		std::vector<uint8> attribute = std::vector<uint8>(0x20, 0);

		GuestMemory* guestMemory = nullptr;

		std::vector<uint8> latches{ 0xFF, 0xFF, 0xFF, 0xFF };
		std::vector<uint8> cachedBgraBuffer;
		std::vector<uint8> cachedRgbBuffer;

		int64
			cachedVersion = -1,
			version = 0
		;

		uint8
			miscOutput = 0x67,
			crtcIndex = 0,
			sequencerIndex = 0,
			graphicsIndex = 0,
			attributeIndex = 0,
			dacMask = 0xFF,
			dacReadIndex = 0,
			dacWriteIndex = 0
		;

		int
			dacReadComponent = 0,
			dacWriteComponent = 0,
			cachedWidth = -1,
			cachedHeight = -1
		;

		bool
			attributeFlipFlop = false,
			dacReadMode = false,
			isDirty = true
		;

		int GetVde() const;
		int GetScanlines() const;
		int GetHeight256() const;
		int GetWidth256() const;
		int GetStride256() const;

		bool NormalizeCrtcPort(uint16& port) const;
		uint8 ReadInputStatus1();
		uint8 ReadDacData();
		void WriteDacData(uint8 value);
		void WriteCrtc(int index, uint8 value);
		void InitializeRegisters();
		void InitializePalette();
		static uint8 ScaleDacValue(uint8 value);
		static void CheckVideoAddress(uint32 address);
		static void CheckTextCell(int column, int row);

		int GetStartByte() const;
		int GetPitch() const;
		int PaletteOffset(int colorIndex) const;
		uint64 GetCellAddress(int column, int row) const;
};