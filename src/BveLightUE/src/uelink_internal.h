// What the files of the link to the Unreal Engine application (uelink.cpp, uelink_*.cpp) share besides UeLink
// itself (uelink.h).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bl {

template <typename T>
inline void put(std::vector<uint8_t>& v, const T* p, size_t count = 1) {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(p);
    v.insert(v.end(), b, b + sizeof(T) * count);
}

}  // namespace bl
