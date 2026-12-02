#pragma once

#include "utils.h"

#include <windows.h>
#include <winhvplatform.h>

#include <span>
#include <vector>

class GuestMemory {
	public:
		GuestMemory(WHV_PARTITION_HANDLE partition, uint64 guestAddress, uint64 size);
		~GuestMemory();

		uint64 GetGuestAddress() const { return guestAddress; }
		uint64 GetSize() const { return size; }

		bool Contains(uint64 address) const;

		void Write(uint64 address, std::span<const uint8> data);
		std::vector<uint8> Read(uint64 address, size_t length);

		uint8 Read(uint64 address);
		void Write(uint64 address, uint8 value);
		void Clear();

		void Dispose();

	private:
		static constexpr uint32
			MemCommitReserve = 0x3000,
			PageExecuteReadWrite = 0x40,
			MemRelease = 0x8000,
			MapRead = 0x1,
			MapWrite = 0x2,
			MapExecute = 0x4
		;

		WHV_PARTITION_HANDLE partition = nullptr;
		uint64 guestAddress = 0;
		uint64 size = 0;
		void* hostMemory = nullptr;
		bool disposed = false;

		void* GetHostAddress(uint64 address) const;
		void CheckRange(uint64 address, uint64 length) const;
		void IsDisposed() const;
		void Release();
};