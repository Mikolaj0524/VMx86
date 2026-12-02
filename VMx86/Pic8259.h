#pragma once

#include "Pic8259Controller.h"
#include "utils.h"

class Pic8259 {
	public:
		void WritePort(uint16 port, uint8 value);
		uint8 ReadPort(uint16 port);
		void RequestIrq(int irq);

		bool HasPendingInterrupt() const;
		bool PendingInterrupt(uint8& vector);

	private:
		static constexpr uint16
			MasterCommandPort = 0x20,
			MasterDataPort = 0x21,
			SlaveCommandPort = 0xA0,
			SlaveDataPort = 0xA1
		;

		static constexpr uint8
			MasterDefaultVector = 0x08,
			SlaveDefaultVector = 0x70,
			CascadeIrq = 2,
			CascadeMask = 1 << CascadeIrq
		;

		Pic8259Controller master{ MasterDefaultVector };
		Pic8259Controller slave{ SlaveDefaultVector };

		uint8 GetLine() const;
};