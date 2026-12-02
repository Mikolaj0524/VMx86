#include "Pic8259.h"

#include <stdexcept>
#include <string>

void Pic8259::WritePort(uint16 port, uint8 value) {
	switch (port) {
		case MasterCommandPort: 
			master.WriteCmd(value); 
			break;

		case MasterDataPort:
			master.WriteData(value);
			break;

		case SlaveCommandPort:
			slave.WriteCmd(value);
			break;

		case SlaveDataPort:
			slave.WriteData(value); 
			break;

		default:
			throw std::out_of_range("[PIC] Unhandled port: 0x" + std::to_string(port));
	}
}

uint8 Pic8259::ReadPort(uint16 port) {
	switch (port) {
		case MasterCommandPort: 
			return master.ReadCmd();

		case MasterDataPort: 
			return master.imr;

		case SlaveCommandPort:
			return slave.ReadCmd();

		case SlaveDataPort:
			return slave.imr;

		default:
			throw std::out_of_range("[PIC] Unhandled port: 0x" + std::to_string(port));
	}
}

void Pic8259::RequestIrq(int irq) {
	if (irq < 0 || irq > 15)
		throw std::out_of_range("[PIC] Wrong IRQ.");

	if (irq < 8)
		master.irr |= static_cast<uint8>(1 << irq);
	else
		slave.irr |= static_cast<uint8>(1 << (irq - 8));
}

bool Pic8259::HasPendingInterrupt() const {
	return master.PendingInterrupt(GetLine()) >= 0;
}

uint8 Pic8259::GetLine() const {
	return (slave.PendingInterrupt() >= 0) ? CascadeMask : 0x00;
}

bool Pic8259::PendingInterrupt(uint8& vector) {
	vector = 0;

	int masterIrq = master.PendingInterrupt(GetLine());
	if (masterIrq < 0)
		return false;

	if (masterIrq == CascadeIrq) {
		int slaveIrq = slave.PendingInterrupt();
		if (slaveIrq < 0)
			return false;

		vector = static_cast<uint8>(slave.AcceptInterrupt(slaveIrq));
		master.AcceptInterrupt(CascadeIrq);
		return true;
	}

	vector = static_cast<uint8>(master.AcceptInterrupt(masterIrq));
	return true;
}