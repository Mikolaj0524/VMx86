#include "IdeController.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace fs = std::filesystem;


IdeController::IdeController(std::function<void(int)> requestIrq, const std::optional<std::string>& diskPath, const std::optional<std::string>& cdromPath) : requestIrq(std::move(requestIrq))
{
	if (!this->requestIrq)
		throw std::invalid_argument("[IDE] RequestIrq cannot be empty.");

	if (diskPath.has_value() && fs::exists(*diskPath)) {
		disk = std::make_unique<std::fstream>(*diskPath, std::ios::in | std::ios::out | std::ios::binary);
		if (disk->is_open()) {
			disk->seekg(0, std::ios::end);
			int64 len = disk->tellg();
			std::cout << "[IDE] Primary disk: " << *diskPath << " (" << (len / (1024 * 1024)) << " MB)\n";
		}
	}

	if (!disk || !disk->is_open()) {
		disk = std::make_unique<std::fstream>("Files/disk.img", std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
		if (disk && disk->is_open()) {
			std::vector<uint8> emptyBlock(DefaultDiskBytes, 0);
			disk->write(reinterpret_cast<const char*>(emptyBlock.data()), DefaultDiskBytes);
			disk->flush();
			std::cout << "[IDE] Primary disk created. (" << DefaultDiskBytes << " MB)\n";
		}
		else {
			throw std::runtime_error("[IDE] Failed to init primary disk.");
		}
	}

	disk->seekg(0, std::ios::end);
	int64 diskLen = disk->tellg();
	totalSectors = std::min(static_cast<int64>(diskLen / SectorSize), 0x0FFFFFFFLL);
	defaultCylinders = static_cast<int>(std::clamp(totalSectors / (16 * 63), 1LL, 16383LL));

	if (cdromPath.has_value() && fs::exists(*cdromPath)) {
		cdrom = std::make_unique<std::fstream>(*cdromPath, std::ios::in | std::ios::binary);
		if (cdrom && cdrom->is_open()) {
			cdrom->seekg(0, std::ios::end);
			int64 cdLen = cdrom->tellg();
			totalCdSectors = cdLen / CdSectorSize;
			std::cout << "[IDE] CD-ROM: " << *cdromPath << " (" << (cdLen / (1024 * 1024)) << " MB, sectors: " << totalCdSectors << ")\n";
		}
	}
	else {
		std::cout << "[IDE] No CD-ROM image file found.\n";
	}
}

IdeController::~IdeController() {
	Dispose();
}

void IdeController::Dispose() {
	if (disk && disk->is_open()) {
		disk->flush();
		disk->close();
	}

	if (cdrom && cdrom->is_open())
		cdrom->close();
}

uint8 IdeController::ReadPrimaryRegister(uint16 port) {
	if (port == PriDataPort)
		return static_cast<uint8>(ReadPrimaryData(1));

	int reg = (port == PriCtrlPort) ? 8 : static_cast<int>(port - PriDataPort);
	if (((primaryDriveHead & 0x10) != 0) && reg != 6)
		return 0x00;

	switch (reg) {
		case 1: 
			return primaryError;

		case 2: 
			return primarySectorCount;

		case 3:
			return primarySectorNumber;

		case 4: 
			return primaryCylinderLow;

		case 5: 
			return primaryCylinderHigh;

		case 6: 
			return primaryDriveHead;

		case 7:
		case 8: 
			return primaryStatus;

		default: 
			return 0xFF;
	}
}

void IdeController::WritePrimaryRegister(uint16 port, uint8 value) {
	if (port == PriDataPort) {
		WritePrimaryData(value, 1);
		return;
	}

	if (port == PriCtrlPort) {
		WritePrimaryControl(value);
		return;
	}

	int reg = static_cast<int>(port - PriDataPort);
	switch (reg) {
		case 1: 
			primaryFeatures = value; 
			break;

		case 2: 
			primarySectorCount = value; 
			break;

		case 3: 
			primarySectorNumber = value;
			break;

		case 4: 
			primaryCylinderLow = value; 
			break;
		case 5: 
			primaryCylinderHigh = value; 
			break;
		case 6: 
			primaryDriveHead = static_cast<uint8>(value | 0xA0); 
			break;
		case 7:
			if ((primaryDriveHead & 0x10) == 0)
				ExecutePrimaryCmd(value);
			break;
	}
}

uint32 IdeController::ReadPrimaryData(int size) {
	if (primaryTransfer != Transfer::Read || primaryBufferPosition >= SectorSize)
		return 0;

	uint32 value = 0;
	for (int i = 0; i < size && primaryBufferPosition < SectorSize; i++)
		value |= static_cast<uint32>(primaryBuf[primaryBufferPosition++]) << (8 * i);

	if (primaryBufferPosition >= SectorSize)
		FinishReadPrimary();

	return value;
}

void IdeController::WritePrimaryData(uint32 value, int size) {
	if (primaryTransfer != Transfer::Write)
		return;

	for (int i = 0; i < size && primaryBufferPosition < SectorSize; i++)
		primaryBuf[primaryBufferPosition++] = static_cast<uint8>(value >> (8 * i));

	if (primaryBufferPosition >= SectorSize)
		FinishWritePrimary();
}

uint8 IdeController::ReadSecondaryRegister(uint16 port) {
	if (port == SecDataPort)
		return static_cast<uint8>(ReadSecondaryData(1));

	int reg = (port == SecCtrlPort) ? 8 : static_cast<int>(port - SecDataPort);
	if (((secondaryDriveHead & 0x10) != 0) && reg != 6)
		return 0x00;

	switch (reg) {
		case 1: 
			return secondaryError;

		case 2: 
			return secondarySectorCount;

		case 3: 
			return secondarySectorNumber;

		case 4: 
			return secondaryCylinderLow;

		case 5: 
			return secondaryCylinderHigh;

		case 6:
			return secondaryDriveHead;

		case 7:
		case 8: 
			return secondaryStatus;

		default: 
			return 0xFF;
	}
}

void IdeController::WriteSecondaryRegister(uint16 port, uint8 value) {
	if (port == SecDataPort) {
		WriteSecondaryData(value, 1);
		return;
	}

	if (port == SecCtrlPort) {
		WriteSecondaryControl(value);
		return;
	}

	int reg = static_cast<int>(port - SecDataPort);
	switch (reg) {
		case 1: 
			secondaryFeatures = value; 
			break;

		case 2: 
			secondarySectorCount = value; 
			break;

		case 3: 
			secondarySectorNumber = value; 
			break;

		case 4: 
			secondaryCylinderLow = value; 
			break;

		case 5: 
			secondaryCylinderHigh = value; 
			break;

		case 6: 
			secondaryDriveHead = static_cast<uint8>(value | 0xA0); 
			break;

		case 7:
			if ((secondaryDriveHead & 0x10) == 0)
				ExecuteSecondaryCmd(value);
			break;
	}
}

uint32 IdeController::ReadSecondaryData(int size) {
	if (secondaryBufferPosition >= secondaryBytesRemaining)
		return 0;

	uint32 value = 0;
	for (int i = 0; i < size && secondaryBufferPosition < secondaryBytesRemaining; i++)
		value |= static_cast<uint32>(secondaryBuf[secondaryBufferPosition++]) << (8 * i);

	if (secondaryBufferPosition >= secondaryBytesRemaining) {
		if (secondaryTransfer == Transfer::AtapiRead)
			FinishReadSecondary();
		else
			secondaryTransfer = Transfer::None;
	}

	return value;
}

void IdeController::WriteSecondaryData(uint32 value, int size) {
	if (secondaryTransfer != Transfer::Packet)
		return;

	for (int i = 0; i < size && packetPosition < PacketSize; i++)
		packet[packetPosition++] = static_cast<uint8>(value >> (8 * i));

	if (packetPosition >= PacketSize)
		ExecuteAtapiPacket();
}

uint8 IdeController::ReadBusMaster(int offset) const {
	return busMaster[offset & 0x0F];
}

void IdeController::WriteBusMaster(int offset, uint8 value) {
	offset &= 0x0F;
	busMaster[offset] = (offset == 2) ? static_cast<uint8>(value & 0x60) : value;
}

void IdeController::WritePrimaryControl(uint8 value) {
	bool srst = (value & 0x04) != 0;
	if (srst && !primaryResetting) {
		primaryTransfer = Transfer::None;
		primaryStatus = StatusBusy;
	}
	else if (!srst && primaryResetting) {
		ResetPrimary();
	}

	primaryResetting = srst;
	primaryControl = value;
}

void IdeController::ResetPrimary() {
	primaryTransfer = Transfer::None;
	primaryIdentifyPending = false;
	primaryError = 0x01;
	primarySectorCount = 1;
	primarySectorNumber = 1;
	primaryCylinderLow = 0;
	primaryCylinderHigh = 0;
	primaryDriveHead = 0xA0;
	primaryStatus = Idle;
}

void IdeController::RequestPrimaryIrq() {
	if ((primaryControl & 0x02) == 0)
		requestIrq(PriIrq);
}

void IdeController::ExecutePrimaryCmd(uint8 cmd) {
	if ((cmd >= 0x10 && cmd <= 0x1F) || (cmd >= 0x70 && cmd <= 0x7F)) {
		CompletePrimaryCmd();
		return;
	}

	switch (cmd) {
		case 0xEC:
			IdentifyPrimary();
			break;

		case 0x20:
		case 0x21:
			if (!ResolvePrimary(primaryLba, primarySectorsRemaining)) {
				AbortPrimaryCmd(ErrIdNotFound);
				break;
			}
			ReadPrimarySector();
			break;

		case 0x30:
		case 0x31:
			if (!ResolvePrimary(primaryLba, primarySectorsRemaining)) {
				AbortPrimaryCmd(ErrIdNotFound);
				break;
			}
			primaryBufferPosition = 0;
			primaryTransfer = Transfer::Write;
			primaryError = 0;
			primaryStatus = static_cast<uint8>(Idle | StatusDrq);
			break;

		case 0x40:
		case 0x41: {
			int64 dummyLba = 0;
			int dummyCount = 0;

			if (!ResolvePrimary(dummyLba, dummyCount))
				AbortPrimaryCmd(ErrIdNotFound);
			else
				CompletePrimaryCmd();
			break;
		}

		case 0x90:
			ResetPrimary();
			primaryStatus = Idle;
			RequestPrimaryIrq();
			break;

		case 0x91:
			primaryHeads = (primaryDriveHead & 0x0F) + 1;
			primarySectorsPerTrack = (primarySectorCount == 0) ? 63 : primarySectorCount;
			CompletePrimaryCmd();
			break;

		case 0xEF:
		case 0xE7:
			CompletePrimaryCmd();
			break;

		default:
			AbortPrimaryCmd(ErrAbort);
			break;
	}
}

bool IdeController::ResolvePrimary(int64& lba, int& count) {
	count = (primarySectorCount == 0) ? 256 : primarySectorCount;
	if ((primaryDriveHead & 0x40) != 0) {
		lba = (static_cast<int64>(primaryDriveHead & 0x0F) << 24) | (static_cast<int64>(primaryCylinderHigh) << 16) | (static_cast<int64>(primaryCylinderLow) << 8) | primarySectorNumber;
	}
	else {
		int cyl = (static_cast<int>(primaryCylinderHigh) << 8) | primaryCylinderLow;
		int head = primaryDriveHead & 0x0F;
		int sec = primarySectorNumber;
		if (sec == 0 || head >= primaryHeads || sec > primarySectorsPerTrack) {
			lba = 0;
			return false;
		}
		lba = ((static_cast<int64>(cyl) * primaryHeads + head) * primarySectorsPerTrack) + (sec - 1);
	}

	return lba + count <= totalSectors;
}

void IdeController::ReadPrimarySector() {
	disk->seekg(primaryLba * SectorSize, std::ios::beg);
	disk->read(reinterpret_cast<char*>(primaryBuf.data()), SectorSize);
	std::streamsize readBytes = disk->gcount();
	if (readBytes < SectorSize)
		std::fill(primaryBuf.begin() + readBytes, primaryBuf.end(), 0);

	primaryBufferPosition = 0;
	primaryTransfer = Transfer::Read;
	primaryIdentifyPending = false;
	primaryError = 0;
	primaryStatus = static_cast<uint8>(Idle | StatusDrq);
	RequestPrimaryIrq();
}

void IdeController::FinishReadPrimary() {
	if (primaryIdentifyPending) {
		primaryIdentifyPending = false;
		primaryTransfer = Transfer::None;
		primaryStatus = Idle;
		RequestPrimaryIrq();
		return;
	}

	primarySectorsRemaining--;
	primaryLba++;
	primarySectorCount--;
	if (primarySectorsRemaining > 0) {
		ReadPrimarySector();
	}
	else {
		primaryTransfer = Transfer::None;
		primaryStatus = Idle;
		RequestPrimaryIrq();
	}
}

void IdeController::FinishWritePrimary() {
	disk->seekp(primaryLba * SectorSize, std::ios::beg);
	disk->write(reinterpret_cast<const char*>(primaryBuf.data()), SectorSize);
	primarySectorsRemaining--;
	primaryLba++;
	primarySectorCount--;
	primaryBufferPosition = 0;
	if (primarySectorsRemaining > 0) {
		primaryStatus = static_cast<uint8>(Idle | StatusDrq);
	}
	else {
		primaryTransfer = Transfer::None;
		primaryStatus = Idle;
		disk->flush();
	}
	RequestPrimaryIrq();
}

void IdeController::IdentifyPrimary() {
	std::vector<uint16> w(256, 0);
	int cyls = defaultCylinders;
	int64 chsSectors = static_cast<int64>(cyls) * 16 * 63;

	w[0] = 0x0040;
	w[1] = static_cast<uint16>(cyls);
	w[3] = 16;
	w[6] = 63;
	SetAtaStr(w, 10, 10, "WHPVDISK0001");
	SetAtaStr(w, 23, 4, "1.0");
	SetAtaStr(w, 27, 20, "Virtual ATA Disk");
	w[49] = 0x0200;
	w[51] = 0x0200;
	w[53] = 0x0001;
	w[54] = static_cast<uint16>(cyls);
	w[55] = 16;
	w[56] = 63;
	w[57] = static_cast<uint16>(chsSectors);
	w[58] = static_cast<uint16>(chsSectors >> 16);
	w[60] = static_cast<uint16>(totalSectors);
	w[61] = static_cast<uint16>(totalSectors >> 16);
	w[80] = 0x001E;

	for (int i = 0; i < 256; i++) {
		primaryBuf[i * 2] = static_cast<uint8>(w[i]);
		primaryBuf[i * 2 + 1] = static_cast<uint8>(w[i] >> 8);
	}

	primaryBufferPosition = 0;
	primaryTransfer = Transfer::Read;
	primaryIdentifyPending = true;
	primaryError = 0;
	primaryStatus = static_cast<uint8>(Idle | StatusDrq);
	RequestPrimaryIrq();
}

void IdeController::AbortPrimaryCmd(uint8 err) {
	primaryTransfer = Transfer::None;
	primaryIdentifyPending = false;
	primaryError = err;
	primaryStatus = static_cast<uint8>(Idle | StatusErr);
	RequestPrimaryIrq();
}

void IdeController::CompletePrimaryCmd() {
	primaryTransfer = Transfer::None;
	primaryError = 0;
	primaryStatus = Idle;
	RequestPrimaryIrq();
}

void IdeController::WriteSecondaryControl(uint8 value) {
	bool srst = (value & 0x04) != 0;
	if (srst && !secondaryResetting) {
		secondaryTransfer = Transfer::None;
		secondaryStatus = StatusBusy;
	}
	else if (!srst && secondaryResetting) {
		ResetSecondary();
	}

	secondaryResetting = srst;
	secondaryControl = value;
}

void IdeController::ResetSecondary() {
	secondaryTransfer = Transfer::None;
	secondaryError = 0x01;
	secondarySectorCount = 1;
	secondarySectorNumber = 1;
	secondaryCylinderLow = 0x14;
	secondaryCylinderHigh = 0xEB;
	secondaryDriveHead = 0xA0;
	secondaryStatus = (cdrom && cdrom->is_open()) ? Idle : static_cast<uint8>(Idle | StatusErr);
}

void IdeController::RequestSecondaryIrq() {
	if ((secondaryControl & 0x02) == 0)
		requestIrq(SecIrq);
}

void IdeController::ExecuteSecondaryCmd(uint8 cmd) {
	switch (cmd) {
		case 0xA0:
			if (!cdrom || !cdrom->is_open()) {
				AbortSecondaryCmd(ErrIdNotFound);
				break;
			}
			secondaryIdentifyPending = false;
			secondaryTransfer = Transfer::Packet;
			packetPosition = 0;
			secondaryCylinderLow = 8;
			secondaryCylinderHigh = 0;
			secondarySectorCount = 1;
			secondaryStatus = static_cast<uint8>(Idle | StatusDrq);
			break;

		case 0xA1:
			IdentifySecondary();
			break;

		case 0x08:
			ResetSecondary();
			secondaryStatus = 0x00;
			break;

		case 0x90:
			ResetSecondary();
			secondaryStatus = (cdrom && cdrom->is_open()) ? Idle : static_cast<uint8>(Idle | StatusErr);
			RequestSecondaryIrq();
			break;

		case 0xEF:
		case 0xE7:
			secondaryTransfer = Transfer::None;
			secondaryError = 0;
			secondaryStatus = Idle;
			RequestSecondaryIrq();
			break;

		default:
			secondarySectorCount = 1;
			secondarySectorNumber = 1;
			secondaryCylinderLow = 0x14;
			secondaryCylinderHigh = 0xEB;
			AbortSecondaryCmd(ErrAbort);
			break;
	}
}

void IdeController::IdentifySecondary() {
	std::vector<uint16> w(256, 0);
	w[0] = 0x8500;
	SetAtaStr(w, 10, 20, "WHPCDROM000000000001");
	SetAtaStr(w, 23, 4, "1.0");
	SetAtaStr(w, 27, 40, "WHP Virtual CD-ROM");
	w[49] = 0x0200;
	w[53] = 0x0003;
	w[64] = 0x0003;
	w[67] = 120;
	w[68] = 120;

	for (int i = 0; i < 256; i++) {
		secondaryBuf[i * 2] = static_cast<uint8>(w[i]);
		secondaryBuf[i * 2 + 1] = static_cast<uint8>(w[i] >> 8);
	}

	secondaryBufferPosition = 0;
	secondaryBytesRemaining = 512;
	secondaryIdentifyPending = true;
	secondaryTransfer = Transfer::AtapiRead;
	secondaryError = 0;
	secondaryStatus = static_cast<uint8>(Idle | StatusDrq);
	RequestSecondaryIrq();
}

void IdeController::ExecuteAtapiPacket() {
	uint8 scsiCmd = packet[0];
	sectorsRemaining = 0;

	switch (scsiCmd) {
		case 0x00:
			CompleteAtapiCmd();
			break;

		case 0x03: {
			int allocLen = packet[4];
			std::fill(secondaryBuf.begin(), secondaryBuf.begin() + 18, 0);
			secondaryBuf[0] = 0x70;
			secondaryBuf[2] = (cdrom && cdrom->is_open()) ? 0x00 : 0x02;
			secondaryBytesRemaining = std::min(allocLen, 18);
			StartAtapiTransfer(secondaryBytesRemaining);
			break;
		}

		case 0x12: {
			int allocLen = packet[4];
			std::fill(secondaryBuf.begin(), secondaryBuf.begin() + 36, 0);
			secondaryBuf[0] = 0x05;
			secondaryBuf[1] = 0x80;
			secondaryBuf[2] = 0x02;
			secondaryBuf[3] = 0x21;
			secondaryBuf[4] = 31;
			SetAscii(secondaryBuf, 8, 8, "WHP");
			SetAscii(secondaryBuf, 16, 16, "Virtual CD-ROM");
			SetAscii(secondaryBuf, 32, 4, "1.0");
			secondaryBytesRemaining = std::min(allocLen, 36);
			StartAtapiTransfer(secondaryBytesRemaining);
			break;
		}

		case 0x1E:
			CompleteAtapiCmd();
			break;

		case 0x25: {
			std::fill(secondaryBuf.begin(), secondaryBuf.begin() + 8, 0);
			int64 maxLba = std::max(0LL, totalCdSectors - 1);
			secondaryBuf[0] = static_cast<uint8>(maxLba >> 24);
			secondaryBuf[1] = static_cast<uint8>(maxLba >> 16);
			secondaryBuf[2] = static_cast<uint8>(maxLba >> 8);
			secondaryBuf[3] = static_cast<uint8>(maxLba);
			secondaryBuf[4] = 0;
			secondaryBuf[5] = 0;
			secondaryBuf[6] = static_cast<uint8>(CdSectorSize >> 8);
			secondaryBuf[7] = static_cast<uint8>(CdSectorSize & 0xFF);
			secondaryBytesRemaining = 8;
			StartAtapiTransfer(8);
			break;
		}

		case 0x28:
		case 0xA8: {
			uint32 lba = (static_cast<uint32>(packet[2]) << 24) | (static_cast<uint32>(packet[3]) << 16) | (static_cast<uint32>(packet[4]) << 8) | packet[5];
			int64 transferLen = (scsiCmd == 0x28) ? ((static_cast<int64>(packet[7]) << 8) | packet[8]) : ((static_cast<int64>(packet[6]) << 24) | (static_cast<int64>(packet[7]) << 16) | (static_cast<int64>(packet[8]) << 8) | packet[9]);

			if (!cdrom || !cdrom->is_open() || lba >= totalCdSectors) {
				AbortSecondaryCmd(ErrIdNotFound);
				break;
			}

			if (transferLen == 0) {
				CompleteAtapiCmd();
				break;
			}

			readLba = lba;
			sectorsRemaining = static_cast<int>(std::min(transferLen, totalCdSectors - lba));
			LoadNextBlock();
			break;
		}

		case 0x42: {
			bool subQ = (packet[2] & 0x40) != 0;
			int allocLen = (static_cast<int>(packet[7]) << 8) | packet[8];
			std::fill(secondaryBuf.begin(), secondaryBuf.begin() + 16, 0);
			secondaryBuf[1] = 0x15;
			int len = 4;
			if (subQ) {
				secondaryBuf[3] = 12;
				secondaryBuf[4] = 1;
				secondaryBuf[5] = 0x14;
				secondaryBuf[6] = 1;
				secondaryBuf[7] = 1;
				len = 16;
			}
			int bytes = std::min(allocLen, len);
			if (bytes <= 0) {
				CompleteAtapiCmd();
				break;
			}
			StartAtapiTransfer(bytes);
			break;
		}

		case 0x1B:
		case 0x2B:
			CompleteAtapiCmd();
			break;

		case 0x43: {
			bool msf = (packet[1] & 0x02) != 0;
			int format = packet[2] & 0x0F;
			if (format == 0 && (packet[9] >> 6) != 0)
				format = packet[9] >> 6;

			int allocLen = (static_cast<int>(packet[7]) << 8) | packet[8];
			std::fill(secondaryBuf.begin(), secondaryBuf.begin() + 32, 0);
			int len = 0;

			if (format == 1) {
				secondaryBuf[1] = 0x0A;
				secondaryBuf[2] = 1;
				secondaryBuf[3] = 1;
				secondaryBuf[5] = 0x14;
				secondaryBuf[6] = 1;
				SetCdAddress(secondaryBuf, 8, 0, msf);
				len = 12;
			}
			else {
				secondaryBuf[1] = 0x12;
				secondaryBuf[2] = 1;
				secondaryBuf[3] = 1;
				secondaryBuf[5] = 0x14;
				secondaryBuf[6] = 1;
				SetCdAddress(secondaryBuf, 8, 0, msf);
				secondaryBuf[13] = 0x14;
				secondaryBuf[14] = 0xAA;
				SetCdAddress(secondaryBuf, 16, totalCdSectors, msf);
				len = 20;
			}

			int bytes = std::min(allocLen, len);
			if (bytes <= 0) {
				CompleteAtapiCmd();
				break;
			}
			StartAtapiTransfer(bytes);
			break;
		}

		case 0x46:
		case 0x4A:
		case 0x5A: {
			int allocLen = (static_cast<int>(packet[7]) << 8) | packet[8];
			std::fill(secondaryBuf.begin(), secondaryBuf.begin() + std::min(allocLen, SecondaryBufferSize), 0);
			secondaryBuf[0] = 0;
			secondaryBuf[1] = 8;
			secondaryBytesRemaining = std::min(allocLen, 8);
			StartAtapiTransfer(secondaryBytesRemaining);
			break;
		}

		default:
			AbortSecondaryCmd(ErrAbort);
			break;
	}
}

void IdeController::LoadNextBlock() {
	int sectors = std::min(sectorsRemaining, DrqSectors);
	int bytes = sectors * CdSectorSize;

	cdrom->seekg(readLba * CdSectorSize, std::ios::beg);
	cdrom->read(reinterpret_cast<char*>(secondaryBuf.data()), bytes);
	std::streamsize readBytes = cdrom->gcount();
	if (readBytes < bytes)
		std::fill(secondaryBuf.begin() + readBytes, secondaryBuf.begin() + bytes, 0);

	readLba += sectors;
	sectorsRemaining -= sectors;
	StartAtapiTransfer(bytes);
}

void IdeController::StartAtapiTransfer(int bytes) {
	secondaryBufferPosition = 0;
	secondaryBytesRemaining = bytes;
	secondaryTransfer = Transfer::AtapiRead;
	secondaryCylinderLow = static_cast<uint8>(bytes & 0xFF);
	secondaryCylinderHigh = static_cast<uint8>(bytes >> 8);
	secondarySectorCount = 2;
	secondaryStatus = static_cast<uint8>(Idle | StatusDrq);
	RequestSecondaryIrq();
}

void IdeController::CompleteAtapiCmd() {
	secondaryTransfer = Transfer::None;
	secondaryError = 0;
	secondaryCylinderLow = 0;
	secondaryCylinderHigh = 0;
	secondarySectorCount = 3;
	secondaryStatus = Idle;
	RequestSecondaryIrq();
}

void IdeController::FinishReadSecondary() {
	if (sectorsRemaining > 0) {
		LoadNextBlock();
		return;
	}

	secondaryTransfer = Transfer::None;
	secondaryError = 0;
	if (secondaryIdentifyPending) {
		secondaryIdentifyPending = false;
		secondaryCylinderLow = 0x14;
		secondaryCylinderHigh = 0xEB;
		secondarySectorCount = 1;
	}
	else {
		secondaryCylinderLow = 0;
		secondaryCylinderHigh = 0;
		secondarySectorCount = 3;
	}
	secondaryStatus = Idle;
	RequestSecondaryIrq();
}

void IdeController::AbortSecondaryCmd(uint8 err) {
	secondaryTransfer = Transfer::None;
	secondaryError = err;
	secondaryStatus = static_cast<uint8>(Idle | StatusErr);
	RequestSecondaryIrq();
}

void IdeController::SetCdAddress(std::vector<uint8>& buf, int offset, int64 lba, bool msf) {
	if (msf) {
		int64 t = lba + 150;
		buf[offset] = 0;
		buf[offset + 1] = static_cast<uint8>(t / 75 / 60);
		buf[offset + 2] = static_cast<uint8>(t / 75 % 60);
		buf[offset + 3] = static_cast<uint8>(t % 75);
	}
	else {
		buf[offset] = static_cast<uint8>(lba >> 24);
		buf[offset + 1] = static_cast<uint8>(lba >> 16);
		buf[offset + 2] = static_cast<uint8>(lba >> 8);
		buf[offset + 3] = static_cast<uint8>(lba);
	}
}

void IdeController::SetAtaStr(std::vector<uint16>& words, int start, int wordCount, const std::string& text) {
	std::string padded = text;
	if (padded.length() < static_cast<size_t>(wordCount * 2))
		padded.append(wordCount * 2 - padded.length(), ' ');
	else
		padded = padded.substr(0, wordCount * 2);

	for (int i = 0; i < wordCount; i++)
		words[start + i] = static_cast<uint16>((padded[2 * i] << 8) | padded[2 * i + 1]);
}

void IdeController::SetAscii(std::vector<uint8>& buf, int start, int len, const std::string& text) {
	std::string padded = text;
	if (padded.length() < static_cast<size_t>(len))
		padded.append(len - padded.length(), ' ');
	else
		padded = padded.substr(0, len);

	for (int i = 0; i < len; i++)
		buf[start + i] = static_cast<uint8>(padded[i]);
}