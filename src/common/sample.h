#pragma once

// One reading taken by the monitor every second.
struct Sample {
    int    number = 0;              // sample count: 1, 2, 3 ...
    double cpu_pct = 0.0;           // 0..100
    unsigned long long mem_total_kb = 0;
    unsigned long long mem_avail_kb = 0;
    unsigned long long pgmajfault = 0;   // change since last sample
    unsigned long long pswpin = 0;       // change since last sample
    unsigned long long pswpout = 0;      // change since last sample
    double psi_some_avg10 = -1.0;   // -1 means PSI not available
    double psi_full_avg10 = -1.0;

    double mem_avail_pct() const {
        if (mem_total_kb == 0) return 0.0;
        return 100.0 * mem_avail_kb / mem_total_kb;
    }
};