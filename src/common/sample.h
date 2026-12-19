#pragma once
#include <cstdint>
#include <chrono>

// One reading taken by the monitor thread every second.
struct Sample {
    std::chrono::steady_clock::time_point timestamp;
    double   cpu_pct        = 0.0;   // 0..100, computed from /proc/stat deltas
    uint64_t mem_total_kb   = 0;     // MemTotal
    uint64_t mem_avail_kb   = 0;     // MemAvailable
    uint64_t pgmajfault     = 0;     // delta since last sample
    uint64_t pswpin         = 0;     // delta since last sample
    uint64_t pswpout        = 0;     // delta since last sample
    double   psi_some_avg10 = -1.0;  // -1 means PSI not available
    double   psi_full_avg10 = -1.0;

    double mem_avail_pct() const {
        return mem_total_kb ? 100.0 * mem_avail_kb / mem_total_kb : 0.0;
    }
};