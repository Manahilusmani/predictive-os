#include <iostream>
#include <cstdio>
#include <unistd.h>
#include "monitor.h"
#include "shutdown.h"

using namespace std;

// ---------- helper functions: read /proc files ----------

// /proc/stat, first line: cpu user nice system idle iowait irq softirq steal
bool read_cpu(unsigned long long& total, unsigned long long& idle) {
    FILE* f = fopen("/proc/stat", "r");
    if (f == NULL) return false;
    char line[256];
    unsigned long long v[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    if (fgets(line, sizeof(line), f) == NULL) {
        fclose(f);
        return false;
    }
    fclose(f);
    sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
           &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    total = 0;
    for (int i = 0; i < 8; i++) total += v[i];
    idle = v[3] + v[4];   // idle + iowait
    return true;
}

// /proc/meminfo: MemTotal and MemAvailable (in kB)
void read_meminfo(unsigned long long& total, unsigned long long& avail) {
    FILE* f = fopen("/proc/meminfo", "r");
    if (f == NULL) return;
    char line[256];
    unsigned long long x;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "MemTotal: %llu kB", &x) == 1) total = x;
        if (sscanf(line, "MemAvailable: %llu kB", &x) == 1) avail = x;
    }
    fclose(f);
}

// /proc/vmstat: counters that only keep increasing
void read_vmstat(unsigned long long& maj, unsigned long long& swin,
                 unsigned long long& swout) {
    FILE* f = fopen("/proc/vmstat", "r");
    if (f == NULL) return;
    char line[256];
    unsigned long long x;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "pgmajfault %llu", &x) == 1) maj = x;
        if (sscanf(line, "pswpin %llu", &x) == 1) swin = x;
        if (sscanf(line, "pswpout %llu", &x) == 1) swout = x;
    }
    fclose(f);
}

// /proc/pressure/memory: lines "some avg10=0.00 ..." and "full avg10=0.00 ..."
void read_psi(double& some, double& full) {
    some = -1.0;
    full = -1.0;                       // -1 means not available
    FILE* f = fopen("/proc/pressure/memory", "r");
    if (f == NULL) return;
    char line[256];
    double x;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "some avg10=%lf", &x) == 1) some = x;
        if (sscanf(line, "full avg10=%lf", &x) == 1) full = x;
    }
    fclose(f);
}

// ---------- the monitor thread ----------

void* monitor_thread(void* arg) {
    MonitorArgs* a = (MonitorArgs*)arg;
    cout << "[monitor] started" << endl;

    // First reading is only the starting point for the differences.
    unsigned long long prev_total = 0, prev_idle = 0;
    read_cpu(prev_total, prev_idle);

    unsigned long long prev_maj = 0, prev_swin = 0, prev_swout = 0;
    read_vmstat(prev_maj, prev_swin, prev_swout);

    int n = 0;
    while (!g_shutdown) {
        sleep(1);                      // one sample per second
        if (g_shutdown) break;

        Sample s;
        n++;
        s.number = n;

        // CPU: use the DIFFERENCE between two readings
        unsigned long long total = 0, idle = 0;
        if (read_cpu(total, idle)) {
            unsigned long long dt = total - prev_total;
            unsigned long long di = idle - prev_idle;
            if (dt > 0) s.cpu_pct = 100.0 * (dt - di) / dt;
            prev_total = total;
            prev_idle = idle;
        }

        // Memory
        read_meminfo(s.mem_total_kb, s.mem_avail_kb);

        // Paging: counters are cumulative, so store the difference
        unsigned long long maj = prev_maj, swin = prev_swin, swout = prev_swout;
        read_vmstat(maj, swin, swout);
        s.pgmajfault = maj - prev_maj;
        s.pswpin = swin - prev_swin;
        s.pswpout = swout - prev_swout;
        prev_maj = maj;
        prev_swin = swin;
        prev_swout = swout;

        // Pressure
        read_psi(s.psi_some_avg10, s.psi_full_avg10);

        a->buffer->push(s);
    }

    cout << "[monitor] stopped" << endl;
    return NULL;
}