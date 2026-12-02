#include "GuestMemory.h"

#include <cstring>
#include <stdexcept>
#include <system_error>

GuestMemory::GuestMemory(WHV_PARTITION_HANDLE partition, uint64 guestAddress, uint64 size) : partition(partition), guestAddress(guestAddress), size(size)
{
	if (partition == nullptr || partition == INVALID_HANDLE_VALUE)
		throw std::invalid_argument("[GM] Wrong WHP partition.");

	if (size == 0 || (guestAddress & 0xFFF) != 0 || (size & 0xFFF) != 0)
		throw std::invalid_argument("[GM] Wrong memory address and size.");

	hostMemory = VirtualAlloc(nullptr, static_cast<SIZE_T>(size), MemCommitReserve, PageExecuteReadWrite);
	if (hostMemory == nullptr) {
		DWORD error = GetLastError();
		throw std::system_error(static_cast<int>(error), std::system_category(), "[GM] VirtualAlloc failed.");
	}

	HRESULT hr = WHvMapGpaRange(partition, hostMemory, guestAddress, size, static_cast<WHV_MAP_GPA_RANGE_FLAGS>(MapRead | MapWrite | MapExecute));
	if (FAILED(hr)) {
		VirtualFree(hostMemory, 0, MemRelease);
		hostMemory = nullptr;
		throw std::system_error(hr, std::system_category(), "[GM] WHvMapGpaRange failed.");
	}
}

GuestMemory::~GuestMemory() {
	Release();
}

bool GuestMemory::Contains(uint64 address) const {
	return !disposed && address >= guestAddress && (address - guestAddress) < size;
}

void GuestMemory::Write(uint64 address, std::span<const uint8> data) {
	IsDisposed();
	CheckRange(address, data.size());
	if (data.empty())
		return;

	std::memcpy(GetHostAddress(address), data.data(), data.size());
}

std::vector<uint8> GuestMemory::Read(uint64 address, size_t length) {
	IsDisposed();
	CheckRange(address, length);

	std::vector<uint8> data(length);
	if (length > 0)
		std::memcpy(data.data(), GetHostAddress(address), length);

	return data;
}

uint8 GuestMemory::Read(uint64 address) {
	IsDisposed();
	CheckRange(address, 1);
	return *static_cast<uint8*>(GetHostAddress(address));
}

void GuestMemory::Write(uint64 address, uint8 value) {
	IsDisposed();
	CheckRange(address, 1);
	*static_cast<uint8*>(GetHostAddress(address)) = value;
}

void GuestMemory::Clear() {
	IsDisposed();
	if (hostMemory != nullptr && size > 0)
		std::memset(hostMemory, 0, static_cast<size_t>(size));
}

void GuestMemory::Dispose() {
	Release();
}

void* GuestMemory::GetHostAddress(uint64 address) const {
	return static_cast<char*>(hostMemory) + static_cast<size_t>(address - guestAddress);
}

void GuestMemory::CheckRange(uint64 address, uint64 length) const {
	if (address < guestAddress)
		throw std::out_of_range("address");

	uint64 offset = address - guestAddress;
	if (offset > size || length > size - offset)
		throw std::out_of_range("[GM] Address out of bounds.");
}

void GuestMemory::IsDisposed() const {
	if (disposed)
		throw std::runtime_error("[GM] Object has been disposed.");
}

void GuestMemory::Release() {
	if (disposed)
		return;

	disposed = true;
	if (hostMemory == nullptr)
		return;

	WHvUnmapGpaRange(partition, guestAddress, size);
	VirtualFree(hostMemory, 0, MemRelease);
	hostMemory = nullptr;
}