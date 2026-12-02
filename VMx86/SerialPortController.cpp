#include "SerialPortController.h"

#include <stdexcept>
#include <utility>

SerialPortController::SerialPortController(uint16 basePort, int irq, std::function<void(int)> requestIrq) : basePort(basePort), irq(irq), requestIrq(std::move(requestIrq))
{
	if (!this->requestIrq)
		throw std::invalid_argument("[SERIAL] RequestIrq cannot be empty.");
}

uint8 SerialPortController::Read(uint16 port) {
	int offset = static_cast<int>(port - basePort);
	bool dlab = (lcr & DlabBit) != 0;

	switch (offset) {
		case 0:
			return dlab ? dll : ReadRxBuffer();

		case 1:
			return dlab ? dlm : ier;

		case 2:
			return GetIir();

		case 3:
			return lcr;

		case 4:
			return mcr;

		case 5:
			UpdateLsr();
			return lsr;

		case 6:
			return msr;

		case 7:
			return scr;

		default:
			return 0xFF;
	}
}

void SerialPortController::Write(uint16 port, uint8 value) {
	int offset = static_cast<int>(port - basePort);
	bool dlab = (lcr & DlabBit) != 0;

	switch (offset) {
		case 0:
			if (dlab)
				dll = value;
			else
				TransmitByte(value);

			break;

		case 1:
			if (dlab) {
				dlm = value;
			}
			else {
				ier = static_cast<uint8>(value & 0x0F);
				CheckInterrupts();
			}
			break;

		case 2:
			fcr = value;
			if ((fcr & RxFifoClearBit) != 0)
				rxQueue = {};

			if ((fcr & TxFifoClearBit) != 0)
				txBuffer.clear();

			break;

		case 3:
			lcr = value;
			break;

		case 4:
			mcr = value;
			break;

		case 5:
		case 6:
			break;

		case 7:
			scr = value;
			break;
	}
}

void SerialPortController::ReceiveData(uint8 data) {
	rxQueue.push(data);
	lsr |= RxReadyBit;

	if ((ier & IrqRxReady) == 0)
		return;

	iir = IirRxData;
	requestIrq(irq);
}

uint8 SerialPortController::ReadRxBuffer() {
	if (rxQueue.empty())
		return 0x00;

	uint8 b = rxQueue.front();
	rxQueue.pop();
	if (rxQueue.empty())
		lsr &= static_cast<uint8>(~RxReadyBit);

	return b;
}

void SerialPortController::TransmitByte(uint8 value) {
	txBuffer.push_back(value);
	lsr |= TxEmptyBits;

	if ((ier & IrqTxEmpty) == 0)
		return;

	iir = IirTxEmpty;
	requestIrq(irq);
}

uint8 SerialPortController::GetIir() {
	uint8 current = iir;
	if ((iir & 0x0E) == IirTxEmpty)
		iir = IirNone;

	return current;
}

void SerialPortController::UpdateLsr() {
	if (!rxQueue.empty())
		lsr |= RxReadyBit;
	else
		lsr &= static_cast<uint8>(~RxReadyBit);

	lsr |= TxEmptyBits;
}

void SerialPortController::CheckInterrupts() {
	if ((ier & IrqRxReady) != 0 && !rxQueue.empty()) {
		iir = IirRxData;
		requestIrq(irq);
	}
}