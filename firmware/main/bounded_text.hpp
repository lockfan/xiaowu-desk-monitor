#pragma once

#include <cstddef>

namespace component {

template <size_t Capacity>
constexpr bool copy_bounded_text(const char *source, char (&destination)[Capacity]) {
    if (Capacity == 0) return false;
    destination[0] = '\0';
    if (!source) return false;
    for (size_t index = 0; index < Capacity; ++index) {
        const char value = source[index];
        if (value == '\0') {
            destination[index] = '\0';
            return true;
        }
        destination[index] = value;
    }
    destination[0] = '\0';
    return false;
}

} // namespace component
