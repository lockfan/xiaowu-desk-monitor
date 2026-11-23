#pragma once

#include <cstddef>

namespace ai_usage_poll_policy {
// A configured idle account still owns its deadline and cached token.
// Only an unused slot with no outstanding job can accept another identity.
template <typename Slot>
constexpr std::size_t first_free_slot(const Slot *slots, std::size_t count) {
    for (std::size_t index = 0; index < count; ++index)
        if (!slots[index].used && !slots[index].in_flight) return index;
    return count;
}
}
