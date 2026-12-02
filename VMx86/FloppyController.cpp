#include "FloppyController.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <utility>


FloppyController::FloppyController(std::function<void(int)> requestIrq, DmaController& dma, const std::optional<std::string>& filePath) : requestIrq(std::move(requestIrq)), dma(dma)
{
	if (!this->requestIrq)
		throw std::invalid_argument("[FLOPPY] RequestIrq cannot be empty.");

	ChangeDisk(filePath.has_value() ? filePath : defaultPath);
}

void FloppyController::ChangeDisk(const std::optional<std::string>& imagePath) {
	currentPath = imagePath.has_value() ? *imagePath : defaultPath;
	writeProtected = false;
	tracks = 0;
	heads = 0;
	sectorsPerTrack = 0;
	diskChanged = true;

	if (!fs::exists(currentPath)) {
		std::cout << "[FLOPPY] Floppy file not found. [" << currentPath << "]" << std::endl;
		return;
	}

	try {
		std::ifstream stream(currentPath, std::ios::binary | std::ios::ate);
		if (stream) {
			int64 size = stream.tellg();
			stream.close();

			lastWrite = fs::last_write_time(currentPath);

			for (const auto& format : Formats) {
				if (format.size != size)
					continue;

				tracks = format.tracks;
				heads = format.heads;
				sectorsPerTrack = format.sectorsPerTrack;

				{
					std::fstream testStream(currentPath, std::ios::in | std::ios::out);
					writeProtected = !testStream.is_open();
				}

				std::cout << "[FLOPPY] Loaded disc. (size: " << (size / 1024) << "KB, tracks: " << tracks << ", heads: " << heads << std::endl;
				return;
			}

			std::cout << "[FLOPPY] Wrong floppy image size." << std::endl;
		}
	}
	catch (const std::exception& ex) {
		std::cout << "[FLOPPY] Unable to open floppy file. \n\Exception: " << ex.what() << std::endl;
	}
}

void FloppyController::Check() {
	if (!fs::exists(currentPath))
		return;

	try {
		auto currentTime = fs::last_write_time(currentPath);
		if (currentTime != lastWrite || tracks == 0) {

			std::cout << "[FLOPPY] Detected change of floppy." << std::endl;
			ChangeDisk(currentPath);
		}
	}
	catch (...) {}
}

uint8 FloppyController::Read(uint16 port) {
	switch (port) {
	case DorPort:
		return dor;

	case MsrDsrPort:
		return ReadStatus();

	case DataPort:
		return ReadData();

	case DirCcrPort:
		Check();
		return static_cast<uint8>(((dor & 0x03) == 0 && diskChanged) ? 0x80 : 0x00);

	default:
		return 0xFF;
	}
}

void FloppyController::Write(uint16 port, uint8 value) {
	switch (port) {
	case DorPort:
		WriteDor(value);
		break;

	case MsrDsrPort:
		dsr = static_cast<uint8>(value & 0x7F);
		if ((value & 0x80) != 0) {
			EnterReset();
			inReset = false;
			LeaveReset();
		}
		break;

	case DataPort:
		WriteData(value);
		break;

	case DirCcrPort:
		ccr = static_cast<uint8>(value & 0x03);
		break;
	}
}

uint8 FloppyController::ReadStatus() {
	if (inReset)
		return 0x00;

	switch (phase) {
	case Phase::Command:
		return 0x90;

	case Phase::Result:
		return 0xD0;

	default:
		return 0x80;
	}
}

void FloppyController::WriteDor(uint8 value) {
	if ((value & 0x04) == 0) {
		// std::cout << "[FLOPPY] DOR=" << std::to_string(value) << std::endl;
	}

	uint8 old = dor;
	dor = value;

	if ((value & 0x04) == 0) {
		if (!inReset)
			EnterReset();

		inReset = true;
		return;
	}

	if (inReset) {
		inReset = false;
		LeaveReset();
		return;
	}

	if ((old & 0x08) == 0 && (value & 0x08) != 0 && irqLine)
		requestIrq(FloppyIrq);
}

void FloppyController::EnterReset() {
	phase = Phase::Idle;
	commandLength = 0;
	commandExpected = 0;
	resultLength = 0;
	resultPosition = 0;
	irqLine = false;
	seekInterruptPending = false;
	resetPollCount = 0;
	pcn.fill(0);
}

void FloppyController::LeaveReset() {
	resetPollCount = 4;
	RequestIrq();
}

void FloppyController::RequestIrq() {
	irqLine = true;
	if ((dor & 0x08) != 0)
		requestIrq(FloppyIrq);
}

uint8 FloppyController::ReadData() {
	if (inReset || phase != Phase::Result)
		return 0x00;

	uint8 value = result[resultPosition++];
	if (resultPosition >= resultLength) {
		phase = Phase::Idle;
		resultLength = 0;
		resultPosition = 0;
	}

	return value;
}

void FloppyController::WriteData(uint8 value) {
	if (inReset || phase == Phase::Result)
		return;

	if (phase == Phase::Idle) {
		irqLine = false;
		commandLength = 0;
		commandExpected = CmdLen(value);

		if (commandExpected == 0) {
			SetResult({ 0x80 });
			return;
		}

		phase = Phase::Command;
	}

	command[commandLength++] = value;

	if (commandLength >= commandExpected) {
		phase = Phase::Idle;

		int code = command[0] & 0x1F;
		if (code != 0x03 && code != 0x05 && code != 0x06) {
			// std::cout << "[FLOPPY] CMD, length: " << std::to_string(commandLength) << std::endl;
		}

		Execute();
	}
}

int FloppyController::CmdLen(uint8 first) {
	switch (first & 0x1F) {
		case 0x03: return 3;
		case 0x04: return 2;
		case 0x05: return 9;
		case 0x06: return 9;
		case 0x07: return 2;
		case 0x08: return 1;
		case 0x0A: return 2;
		case 0x0D: return 6;
		case 0x0E: return 1;
		case 0x0F: return 3;
		case 0x10: return 1;
		case 0x12: return 2;
		case 0x13: return 4;
		case 0x14: return 1;
	default: return 0;
	}
}

void FloppyController::SetResult(const std::vector<uint8>& bytes) {
	std::copy(bytes.begin(), bytes.end(), result.begin());
	resultLength = static_cast<int>(bytes.size());
	resultPosition = 0;
	phase = Phase::Result;
}

void FloppyController::Execute() {
	switch (command[0] & 0x1F) {
	case 0x03:
		specify1 = command[1];
		specify2 = command[2];
		break;

	case 0x04:
		DriveStatus();
		break;

	case 0x05:
		ReadWriteData(true);
		break;

	case 0x06:
		ReadWriteData(false);
		break;

	case 0x07:
		Recalib();
		break;

	case 0x08:
		AckIrq();
		break;

	case 0x0A:
		ReadId();
		break;

	case 0x0D:
		FormatTrack();
		break;

	case 0x0E:
		SetResult({
			pcn[0], pcn[1], pcn[2], pcn[3],
			specify1, specify2, 0,
			static_cast<uint8>((locked ? 0x80 : 0) | (perpendicular & 0x7F)),
			configure2, configure3
			});
		break;

	case 0x0F:
		Seek();
		break;

	case 0x10:
		SetResult({ 0x90 });
		break;

	case 0x12:
		perpendicular = command[1];
		break;

	case 0x13:
		configure1 = command[1];
		configure2 = command[2];
		configure3 = command[3];
		break;

	case 0x14:
		locked = (command[0] & 0x80) != 0;
		SetResult({ static_cast<uint8>(locked ? 0x10 : 0x00) });
		break;
	}
}

void FloppyController::DriveStatus() {
	Check();
	int ds = command[1] & 3;
	int head = (command[1] >> 2) & 1;
	uint8 st3 = static_cast<uint8>((head << 2) | ds);

	if (ds == 0) {
		st3 |= 0x28;
		if (pcn[0] == 0)
			st3 |= 0x10;
		if (tracks > 0 && writeProtected)
			st3 |= 0x40;
	}

	SetResult({ st3 });
}

void FloppyController::Recalib() {
	int ds = command[1] & 3;
	resetPollCount = 0;
	pcn[ds] = 0;

	if (ds != 0) {
		pendingSt0 = static_cast<uint8>(0x70 | ds);
	}
	else {
		pendingSt0 = 0x20;
		if (tracks > 0)
			diskChanged = false;
	}

	pendingPcn = 0;
	seekInterruptPending = true;
	RequestIrq();
}

void FloppyController::Seek() {
	int ds = command[1] & 3;
	int head = (command[1] >> 2) & 1;
	uint8 ncn = command[2];

	resetPollCount = 0;
	pcn[ds] = ncn;
	pendingSt0 = static_cast<uint8>(0x20 | (head << 2) | ds);
	pendingPcn = ncn;

	if (ds == 0 && tracks > 0)
		diskChanged = false;

	seekInterruptPending = true;
	RequestIrq();
}

void FloppyController::AckIrq() {
	if (resetPollCount > 0) {
		int n = 4 - resetPollCount;
		resetPollCount--;
		SetResult({ static_cast<uint8>(0xC0 | n), pcn[n] });
	}
	else if (seekInterruptPending) {
		seekInterruptPending = false;
		SetResult({ pendingSt0, pendingPcn });
	}
	else {
		SetResult({ 0x80 });
	}
}

bool FloppyController::DriveReady(int ds) {
	if (ds == 0)
		Check();

	return tracks > 0 && ds == 0;
}

void FloppyController::FinishTransfer(int st0Flags, int head, int ds, uint8 st1, uint8 st2, int c, int h, int r, int n) {
	bool ok = (st0Flags == 0 && st1 == 0 && st2 == 0);
	if (!ok)
		std::cout << "[FLOPPY] CMD ERROR" << std::endl;

	SetResult({ static_cast<uint8>(st0Flags | ((head & 1) << 2) | ds), st1, st2, static_cast<uint8>(c), static_cast<uint8>(h), static_cast<uint8>(r), static_cast<uint8>(n) });
	RequestIrq();
}

void FloppyController::ReadId() {
	int ds = command[1] & 3;
	int head = (command[1] >> 2) & 1;

	if (!DriveReady(ds) || head >= heads) {
		FinishTransfer(0x40, head, ds, 0x01, 0x01, pcn[ds], head, 1, 2);
		return;
	}

	FinishTransfer(0x00, head, ds, 0, 0, pcn[ds], head, nextIdSector, 2);
	nextIdSector = nextIdSector % sectorsPerTrack + 1;
}

void FloppyController::AdvanceSector(int& c, int& h, int& r, bool multiTrack, int eot) {
	r++;
	if (r > eot) {
		r = 1;
		if (multiTrack) {
			h ^= 1;
			if (h == 0)
				c++;
		}
		else {
			c++;
		}
	}
}

void FloppyController::ReadWriteData(bool write) {
	bool multiTrack = (command[0] & 0x80) != 0;
	int ds = command[1] & 3;
	int c = command[2], h = command[3], r = command[4], n = command[5], eot = command[6];

	if (!DriveReady(ds)) {
		FinishTransfer(0x40, h, ds, 0x01, 0x01, c, h, r, n);
		return;
	}

	if (write && writeProtected) {
		FinishTransfer(0x40, h, ds, 0x02, 0, c, h, r, n);
		return;
	}

	while (true) {
		if (n != 2 || c >= tracks || h >= heads || r < 1 || r > sectorsPerTrack) {
			FinishTransfer(0x40, h, ds, 0x04, static_cast<uint8>(c >= tracks ? 0x10 : 0), c, h, r, n);
			return;
		}

		int64 offset = (((static_cast<int64>(c) * heads) + h) * sectorsPerTrack + (r - 1)) * SectorSize;
		bool tc = false;
		int done = 0;

		std::span<uint8> bufferSpan(sectorBuffer.data(), SectorSize);

		if (write) {
			done = dma.Transfer(DmaChannel, bufferSpan, false, tc);
			if (done == 0 && !tc) {
				FinishTransfer(0x40, h, ds, 0x10, 0, c, h, r, n);
				return;
			}

			if (done < SectorSize)
				std::fill(sectorBuffer.begin() + done, sectorBuffer.end(), 0);

			WriteSector(offset);
		}
		else {
			ReadSector(offset);
			done = dma.Transfer(DmaChannel, bufferSpan, true, tc);
			if (done == 0 && !tc) {
				FinishTransfer(0x40, h, ds, 0x10, 0, c, h, r, n);
				return;
			}
		}

		bool atEot = (r >= eot);
		AdvanceSector(c, h, r, multiTrack, eot);

		if (tc) {
			FinishTransfer(0x00, h, ds, 0, 0, c, h, r, n);
			return;
		}

		if (atEot && !(multiTrack && h == 1)) {
			FinishTransfer(0x40, h, ds, 0x80, 0, c, h, r, n);
			return;
		}
	}
}

void FloppyController::FormatTrack() {
	int ds = command[1] & 3;
	int head = (command[1] >> 2) & 1;
	int n = command[2], sc = command[3];
	uint8 filler = command[5];
	int c = pcn[ds];

	if (!DriveReady(ds) || head >= heads) {
		FinishTransfer(0x40, head, ds, 0x01, 0, c, head, 1, n);
		return;
	}

	if (writeProtected) {
		FinishTransfer(0x40, head, ds, 0x02, 0, c, head, 1, n);
		return;
	}

	std::array<uint8, 4> id{};
	int lastC = c, lastH = head, lastR = 1, lastN = n;
	sectorBuffer.fill(filler);

	for (int i = 0; i < sc; i++) {
		std::span<uint8> idSpan(id.data(), id.size());
		bool tc = false;

		int done = dma.Transfer(DmaChannel, idSpan, false, tc);
		if (done < 4) {
			FinishTransfer(0x40, head, ds, 0x10, 0, c, head, lastR, lastN);
			return;
		}

		lastC = id[0];
		lastH = id[1];
		lastR = id[2];
		lastN = id[3];

		if (lastN == 2 && c < tracks && lastR >= 1 && lastR <= sectorsPerTrack)
			WriteSector((((static_cast<int64>(c) * heads) + head) * sectorsPerTrack + (lastR - 1)) * SectorSize);

		if (tc && i < sc - 1)
			break;
	}

	FinishTransfer(0x00, head, ds, 0, 0, lastC, lastH, lastR, lastN);
}

void FloppyController::ReadSector(int64 offset) {
	sectorBuffer.fill(0);
	if (!fs::exists(currentPath))
		return;

	try {
		std::ifstream stream(currentPath, std::ios::binary);
		if (!stream)
			return;

		stream.seekg(offset, std::ios::beg);
		stream.read(reinterpret_cast<char*>(sectorBuffer.data()), SectorSize);
	}
	catch (const std::exception& ex) {
		std::cout << "[FLOPPY] Sector read error. \n\Exception: " << ex.what() << std::endl;
	}
}

void FloppyController::WriteSector(int64 offset) {
	if (writeProtected || !fs::exists(currentPath))
		return;

	try {
		std::fstream stream(currentPath, std::ios::binary | std::ios::in | std::ios::out);
		if (!stream)
			return;

		stream.seekp(offset, std::ios::beg);
		stream.write(reinterpret_cast<const char*>(sectorBuffer.data()), SectorSize);
		stream.flush();
	}
	catch (const std::exception& ex) {
		std::cout << "[FLOPPY] Sector write error. \n\Exception: " << ex.what() << std::endl;
	}
}