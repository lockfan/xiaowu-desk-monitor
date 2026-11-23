#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"

namespace component_config {
namespace store {

// CSG1's manager-only envelope caps each NVS blob payload at 24 KiB. The slot
// record consumes 24 bytes of that budget, so snapshots are capped at 24,552 B.
constexpr size_t MAX_SLOT_BLOB_BYTES = 24 * 1024;
constexpr size_t SLOT_HEADER_BYTES = 24;
constexpr size_t MAX_SNAPSHOT_BYTES = MAX_SLOT_BLOB_BYTES - SLOT_HEADER_BYTES;
constexpr size_t STORAGE_ENVELOPE_BYTES = 12;
constexpr size_t REQUIRED_BUFFER_BYTES = STORAGE_ENVELOPE_BYTES + MAX_SLOT_BLOB_BYTES;

// Validator is called once outside and again inside the store mutex while a
// slot is inspected. It must be deterministic, bounded, reentrant, and must
// not allocate, block, touch NVS, or call back into this store.
using Validator = bool (*)(const uint8_t *snapshot, size_t snapshot_size, void *context);

// Load returns a caller-owned snapshot in `buffer[0..snapshot_size)`. The
// buffer must be PSRAM and at least REQUIRED_BUFFER_BYTES. No component-sized
// arrays are embedded in this store. ESP_ERR_NOT_FOUND means both slots are
// absent. A valid selector is authoritative: if its slot is bad, load fails
// without fallback. Missing/corrupt selector recovers only exactly one valid
// slot; two valid slots are ambiguous and fail. Validation/CRC/format errors
// fail closed. Slot CRC is IEEE CRC-32 over the slot header (CRC field zeroed)
// followed by the opaque snapshot bytes.
esp_err_t load(uint8_t *buffer, size_t buffer_capacity,
               size_t minimum_snapshot_size, Validator validator, void *context,
               size_t &snapshot_size, uint32_t &revision);

// Commit consumes snapshot_buffer[0..snapshot_size) and uses a separate
// manager-owned PSRAM work buffer for slot reads/encoding. Both buffers are
// securely cleared before return. The supplied ranges must not overlap.
// Keeping them separate avoids an internal 24 KiB allocation and avoids
// overwriting the candidate while validating the
// currently selected slot. Peak memory is the simultaneously live request
// snapshot (up to 24,552 B) plus one reusable PSRAM work buffer (24,588 B);
// the caller owns both from validation through this call and may reuse/free
// them only after return. The work buffer is securely cleared on every exit.
esp_err_t commit(uint8_t *snapshot_buffer, size_t snapshot_capacity,
                 uint8_t *work_buffer, size_t work_capacity,
                 size_t snapshot_size, Validator validator, void *context,
                 uint32_t &revision);

} // namespace store
} // namespace component_config
