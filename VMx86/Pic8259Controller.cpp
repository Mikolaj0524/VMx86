#include "Pic8259Controller.h"

Pic8259Controller::Pic8259Controller(uint8 vectorOffset) : offset(vectorOffset)
{

}

void Pic8259Controller::WriteCmd(uint8 value) {
	if ((value & 0x10) != 0) {
		Init(value);
		return;
	}

	if ((value & 0x18) == 0x08) {
		if ((value & 0x02) != 0)
			readIsr = (value & 0x01) != 0;

		return;
	}

	if ((value & 0x20) != 0)
		HandleEoi(value);
}

void Pic8259Controller::WriteData(uint8 value) {
	switch (initStep) {
		case 2:
			offset = static_cast<uint8>(value & 0xF8);
			initStep = singleMode ? (expectIcw4 ? 4 : 0) : 3;
			break;

		case 3:
			initStep = expectIcw4 ? 4 : 0;
			break;

		case 4:
			autoEoi = (value & 0x02) != 0;
			initStep = 0;
			break;

		default:
			imr = value;
			break;
	}
}

uint8 Pic8259Controller::ReadCmd() const {
	return readIsr ? isr : irr;
}

void Pic8259Controller::Init(uint8 value) {
	irr = 0;
	isr = 0;
	imr = 0;
	readIsr = false;

	expectIcw4 = (value & 0x01) != 0;
	singleMode = (value & 0x02) != 0;
	autoEoi = false;
	initStep = 2;
}

void Pic8259Controller::HandleEoi(uint8 value) {
	if ((value & 0x40) != 0) {
		isr = static_cast<uint8>(isr & ~(1 << (value & 0x07)));
		return;
	}

	for (int irq = 0; irq < 8; irq++) {
		if ((isr & (1 << irq)) != 0) {
			isr = static_cast<uint8>(isr & ~(1 << irq));
			return;
		}
	}
}

int Pic8259Controller::Priority() const {
	for (int irq = 0; irq < 8; irq++)
		if ((isr & (1 << irq)) != 0)
			return irq;
	
	return 8;
}

int Pic8259Controller::PendingInterrupt(uint8 extraLines) const {
	uint8 pending = static_cast<uint8>((irr | extraLines) & ~imr);
	int limit = Priority();

	for (int irq = 0; irq < limit; irq++)
		if ((pending & (1 << irq)) != 0)
			return irq;

	return -1;
}

int Pic8259Controller::AcceptInterrupt(int irq) {
	irr = static_cast<uint8>(irr & ~(1 << irq));
	if (!autoEoi)
		isr |= static_cast<uint8>(1 << irq);

	return offset + irq;
}