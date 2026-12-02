#pragma once

#include "utils.h"

#include <array>

class IsaPnpController {
	public:
		IsaPnpController();

		bool IsReadPort(uint16 port) const;
		uint8 Read(uint16 port);
		void Write(uint16 port, uint8 value);

	private:
		enum class PnpState {
			WaitForKey,
			Sleep,
			Isolation,
			Config
		};

		static constexpr uint16
			AddressPort = 0x0279,
			AltAddressPort = 0x03F5,
			WriteDataPort = 0x0A79,
			DefaultReadPort = 0x0303
		;

		static constexpr uint8
			IsolationByte = 0x55,
			MaxCsn = 0x20,
			CmdWaitForKey = 0x02,
			CmdConfig = 0x03
		;

		static constexpr int ConfigRegisterCount = 0x100;

		PnpState state = PnpState::WaitForKey;
		uint8 address = 0;
		uint16 readPort = DefaultReadPort;
		uint8 csn = 1;

		std::array<uint8, ConfigRegisterCount> configRegisters{};

		void InitializeDefaultResources();
		void HandlePnpCommand(uint8 cmd);
};