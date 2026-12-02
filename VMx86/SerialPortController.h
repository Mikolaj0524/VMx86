#pragma once

#include "utils.h"

#include <functional>
#include <queue>
#include <vector>

class SerialPortController {
	public:
		SerialPortController(uint16 basePort, int irqNumber, std::function<void(int)> requestIrq);

		uint8 Read(uint16 port);
		void Write(uint16 port, uint8 value);
		void ReceiveData(uint8 data);

	private:
		static constexpr uint8
			DlabBit = 0x80,
			RxReadyBit = 0x01,
			TxEmptyBits = 0x60,
			RxFifoClearBit = 0x02,
			TxFifoClearBit = 0x04,
			IrqRxReady = 0x01,
			IrqTxEmpty = 0x02,
			IirRxData = 0x04,
			IirTxEmpty = 0x02,
			IirNone = 0x01
		;

		uint8
			dll = 0x01,
			dlm = 0x00,
			ier = 0x00,
			iir = 0x01,
			fcr = 0x00,
			lcr = 0x03,
			mcr = 0x00,
			lsr = 0x60,
			msr = 0xB0,
			scr = 0x00
		;

		uint16 basePort = 0;
		int irq = 0;
		std::function<void(int)> requestIrq;

		std::queue<uint8> rxQueue;
		std::vector<uint8> txBuffer;

		uint8 ReadRxBuffer();
		void TransmitByte(uint8 value);
		uint8 GetIir();
		void UpdateLsr();
		void CheckInterrupts();
};