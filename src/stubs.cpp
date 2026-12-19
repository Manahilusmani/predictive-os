#include <iostream>
#include <unistd.h>
#include "stubs.h"
#include "shutdown.h"

using namespace std;

// Memory below this percent is treated as "not safe".
const double THRESHOLD = 15.0;

// Fake forecaster: reads samples, prints them, sets g_forecast_safe.
void* fake_forecaster_thread(void* arg) {
    StubArgs* a = (StubArgs*)arg;
    cout << "[forecaster] started (stub)" << endl;

    Sample s;
    while (a->buffer->pop(s)) {        // waits until a sample arrives
        cout << "#" << s.number
             << "  cpu=" << (int)s.cpu_pct << "%"
             << "  mem_avail=" << (int)s.mem_avail_pct() << "%"
             << "  majflt=" << s.pgmajfault
             << "  swpin=" << s.pswpin
             << "  swpout=" << s.pswpout
             << "  psi_some=" << s.psi_some_avg10 << endl;

        if (s.mem_avail_pct() < THRESHOLD) {
            if (g_forecast_safe == 1) {            // state just changed
                g_forecast_safe = 0;
                cout << "[forecaster] memory LOW -> forecast NOT safe" << endl;
                if (a->policy_enabled)
                    cout << "[policy] would raise nice value of idle processes" << endl;
                else
                    cout << "[policy] disabled (--no-policy)" << endl;
            }
        } else {
            if (g_forecast_safe == 0) {
                g_forecast_safe = 1;
                cout << "[forecaster] memory recovered -> forecast safe" << endl;
            }
        }
    }

    cout << "[forecaster] stopped" << endl;
    return NULL;
}

// Fake preloader: only "preloads" when the forecast is safe.
void* fake_preloader_thread(void* arg) {
    (void)arg;
    cout << "[preloader] started (stub)" << endl;

    while (!g_shutdown) {
        sleep(3);
        if (g_shutdown) break;
        if (g_forecast_safe == 1)
            cout << "[preloader] forecast safe -> would preload predicted app" << endl;
        else
            cout << "[preloader] forecast NOT safe -> skipping preload" << endl;
    }

    cout << "[preloader] stopped" << endl;
    return NULL;
}