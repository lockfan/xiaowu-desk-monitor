#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include "esp_heap_caps.h"

namespace network {
// Bounded transient network scratch, not a component's latest-data store.
// Explicit C allocation avoids exception/abort paths from libstdc++ new when
// C++ exceptions are disabled. Large buffers must not exhaust internal TLS RAM.
template<class T, size_t Count = 1> class Buffer {
    static_assert(Count > 0 && Count <= SIZE_MAX / sizeof(T));
    static_assert(std::is_trivially_destructible_v<T> && std::is_nothrow_default_constructible_v<T>);
    T *value_ = nullptr;
public:
    Buffer() {
        value_ = static_cast<T *>(heap_caps_calloc(Count, sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!value_ && Count * sizeof(T) <= 1024)
            value_ = static_cast<T *>(heap_caps_calloc(Count, sizeof(T), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        if (value_) for (size_t i = 0; i < Count; ++i) ::new (value_ + i) T{};
    }
    ~Buffer() { heap_caps_free(value_); }
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    explicit operator bool() const { return value_ != nullptr; }
    T *get() const { return value_; }
    T *operator->() const { return value_; }
    T &operator*() const { return *value_; }
    T &operator[](size_t index) const { return value_[index]; }
};
} // namespace network
