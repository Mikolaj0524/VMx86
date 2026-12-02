#pragma once

// Types
typedef unsigned char uint8;
typedef unsigned short uint16;
typedef unsigned int uint32;
typedef unsigned long long uint64;

typedef signed char int8;
typedef short int16;
typedef int int32;
typedef long long int64;


#include <stdexcept>


// Utils
namespace Utils {

    // Numbering starts at 1 from the right.
    constexpr uint8 GetMask(uint8 bit) {
        if (bit == 0 || bit > sizeof(uint8) * 8)
            throw std::out_of_range("Bit index out of range.");

        return static_cast<uint8>(1u << (bit - 1));
    }

}