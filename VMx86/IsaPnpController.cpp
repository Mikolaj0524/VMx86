#include "IsaPnpController.h"

IsaPnpController::IsaPnpController() {
	InitializeDefaultResources();
}

void IsaPnpController::InitializeDefaultResources() {
	configRegisters[0x00] = 0x0A;
	configRegisters[0x01] = 0x01;

	configRegisters[0x04] = 0x41;
	configRegisters[0x05] = 0xD0;
	configRegisters[0x06] = 0x41;
	configRegisters[0x07] = 0x10;
	configRegisters[0x08] = 0x01;
	configRegisters[0x09] = 0x00;
	configRegisters[0x0A] = 0x00;
	configRegisters[0x0B] = 0x00;
	configRegisters[0x0C] = 0x55;
}

bool IsaPnpController::IsReadPort(uint16 port) const {
	return readPort != 0 && port == readPort;
}

uint8 IsaPnpController::Read(uint16 port) {
	if (port == readPort) {
		if (state == PnpState::Isolation)
			return IsolationByte;

		if (state == PnpState::Config)
			return configRegisters[address];
	}
	else if (port == AddressPort) {
		return 0x01;
	}

	return 0xFF;
}

void IsaPnpController::Write(uint16 port, uint8 value) {
	if (port == AddressPort || port == AltAddressPort) {
		if (value == 0x00)
			state = PnpState::WaitForKey;
		else if (state == PnpState::WaitForKey)
			state = PnpState::Isolation;
		else
			address = value;
	}
	else if (port == WriteDataPort) {
		HandlePnpCommand(value);
	}
}

void IsaPnpController::HandlePnpCommand(uint8 cmd) {
	if (cmd == 0x00)
		return;

	if (cmd == CmdWaitForKey) {
		state = PnpState::WaitForKey;
		return;
	}

	if (cmd <= MaxCsn && cmd != CmdConfig)
		csn = cmd;

	state = PnpState::Config;
}