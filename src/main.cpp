#include <iostream>
#include <pthread.h>
#include <unistd.h>
#include <signal.h>
#include <string>
#include "shutdown.h"
#include "sample.h"
#include "bounded_buffer.h"
#include "monitor/monitor.h"

using namespace std;

// Temporary consumer thread: prints every sample.
// Later, the forecaster will take this place.
void* printer_thread(void* arg) {
    BoundedBuffer* buf = (BoundedBuffer*)arg;
    Sample s;
    while (buf->pop(s)) {              // waits until a sample arrives
        cout << "#" << s.number
             << "  cpu=" << (int)s.cpu_pct << "%"
             << "  mem_avail=" << (int)s.mem_avail_pct() << "%"
             << "  majflt=" << s.pgmajfault
             << "  swpin=" << s.pswpin
             << "  swpout=" << s.pswpout
             << "  psi_some=" << s.psi_some_avg10 << endl;
    }
    return NULL;
}

int main(int argc, char* argv[]) {
    bool policy_enabled = true;
    bool preload_enabled = true;

    for (int i = 1; i < argc; i++) {
        string arg = argv[i];
        if (arg == "--no-policy") policy_enabled = false;
        else if (arg == "--no-preload") preload_enabled = false;
        else {
            cerr << "Usage: " << argv[0] << " [--no-policy] [--no-preload]" << endl;
            return 1;
        }
    }

    cout << "Predictive OS started (policy=" << policy_enabled
         << ", preload=" << preload_enabled << ")" << endl;

    install_signal_handlers();

    BoundedBuffer buffer;
    MonitorArgs margs;
    margs.buffer = &buffer;

    pthread_t mon, prn;
    if (pthread_create(&mon, NULL, monitor_thread, &margs) != 0) {
        cerr << "Could not create monitor thread" << endl;
        return 1;
    }
    if (pthread_create(&prn, NULL, printer_thread, &buffer) != 0) {
        cerr << "Could not create printer thread" << endl;
        return 1;
    }

    // Main thread just waits until Ctrl+C
    while (!g_shutdown) {
        sleep(1);
    }

    cout << "Shutting down..." << endl;
    pthread_join(mon, NULL);   // monitor stops first
    buffer.close();            // wake the printer
    pthread_join(prn, NULL);

    cout << "Shutdown clean. Dropped samples: " << buffer.drop_count() << endl;
    return 0;
}