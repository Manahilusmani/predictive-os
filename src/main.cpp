#include <iostream>
#include <pthread.h>
#include <unistd.h>
#include <signal.h>
#include <string>
#include "shutdown.h"
#include "sample.h"
#include "bounded_buffer.h"
#include "monitor/monitor.h"
#include "stubs.h"
#include "preloader/preloader.h"
#include "server/server.h"

using namespace std;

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

    StubArgs sargs;
    sargs.buffer = &buffer;
    sargs.policy_enabled = policy_enabled;

    pthread_t mon, fc, pre, web;

    if (pthread_create(&mon, NULL, monitor_thread, &margs) != 0) {
        cerr << "Could not create monitor thread" << endl;
        return 1;
    }
    if (pthread_create(&fc, NULL, fake_forecaster_thread, &sargs) != 0) {
        cerr << "Could not create forecaster thread" << endl;
        return 1;
    }
    if (preload_enabled) {
        if (pthread_create(&pre, NULL, preloader_thread, NULL) != 0) {
            cerr << "Could not create preloader thread" << endl;
            return 1;
        }
    }

    if (pthread_create(&web, NULL, server_thread, NULL) != 0) {
        cerr << "Could not create server thread" << endl;
        return 1;
    }

    // Main thread just waits until Ctrl+C
    while (!g_shutdown) {
        sleep(1);
    }

    cout << "Shutting down..." << endl;
    pthread_join(mon, NULL);        // monitor stops first
    buffer.close();                 // wake the forecaster
    pthread_join(fc, NULL);
    if (preload_enabled) pthread_join(pre, NULL);
    pthread_join(web, NULL);

    cout << "Shutdown clean. Dropped samples: " << buffer.drop_count() << endl;
    return 0;
}