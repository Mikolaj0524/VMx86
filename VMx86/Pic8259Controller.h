#pragma once

#include "utils.h"

class Pic8259Controller {
	public:
		uint8 
			irr = 0,
			isr = 0,
			imr = 0,
			offset = 0
		;

		bool 
			expectIcw4 = false,
			singleMode = false,
			autoEoi = false,
			readIsr = false
		;

		int initStep = 0;

		Pic8259Controller(uint8 offset);

		void WriteCmd(uint8 value);
		uint8 ReadCmd() const;
		void WriteData(uint8 value);

		int PendingInterrupt(uint8 extraLines = 0) const;
		int AcceptInterrupt(int irq);

	private:
		void Init(uint8 value);
		void HandleEoi(uint8 value);
		int Priority() const;
};