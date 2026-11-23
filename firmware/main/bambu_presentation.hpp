#pragma once

#include <cstddef>
#include <cstdint>

// Convert the volatile event age into the short label used by the printer tile.
// The caller supplies a fixed buffer; this helper never allocates.
void bambu_format_last_event_age(bool known,
                                 uint32_t age_seconds,
                                 bool english,
                                 char *output,
                                 size_t output_size);
