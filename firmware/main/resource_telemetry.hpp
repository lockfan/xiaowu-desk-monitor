#pragma once

namespace resource_telemetry {
// Low-rate, read-only heap and task-stack waterline sample. Runs in the
// existing network-manager task; it creates no task or heap allocation.
void sample_waterline();
} // namespace resource_telemetry
