#include <iostream>
#include <pthread.h>
#include <unistd.h>
#include <signal.h>
#include <string>

#include "shutdown.h"
#include "sample.h"
#include "bounded_buffer.h"
#include "monitor/monitor.h"
#include "forecaster/forecaster.h"
#include "preloader/preloader.h"
#include "server/server.h"

using namespace std;

int main(int argc, char* argv[]) {

    bool policy_enabled = true;
    bool preload_enabled = true;

    // Keep policy in safe dry-run mode during testing
    bool dry_run = true;

    for (int i = 1; i < argc; i++) {
        string arg = argv[i];

        if (arg == "--no-policy")
            policy_enabled = false;

        else if (arg == "--no-preload")
            preload_enabled = false;

        else {
            cerr << "Usage: " << argv[0]
                 << " [--no-policy] [--no-preload]" << endl;
            return 1;
        }
    }

    cout << "Predictive OS started (policy="
         << policy_enabled
         << ", preload=" << preload_enabled
         << ", dry-run=" << dry_run
         << ")" << endl;

    install_signal_handlers();

    BoundedBuffer buffer;

    ForecastState forecastState;

    MonitorArgs margs;
    margs.buffer = &buffer;

    ForecasterArgs fargs;
    fargs.buffer = &buffer;
    fargs.state = &forecastState;
    fargs.policy_enabled = policy_enabled;

    PolicyArgs pargs;
    pargs.buffer = &buffer;
    pargs.state = &forecastState;
    pargs.policy_enabled = policy_enabled;
    pargs.dry_run = dry_run;

    pthread_t mon, fc, pol, pre, web;

    if (pthread_create(&mon, NULL, monitor_thread, &margs) != 0) {
        cerr << "Could not create monitor thread" << endl;
        return 1;
    }

    if (pthread_create(&fc, NULL, forecaster_thread, &fargs) != 0) {
        cerr << "Could not create forecaster thread" << endl;
        g_shutdown = true;
        buffer.close();
        pthread_join(mon, NULL);
        return 1;
    }

    if (policy_enabled) {
        if (pthread_create(&pol, NULL, policy_thread, &pargs) != 0) {
            cerr << "Could not create policy thread" << endl;
            g_shutdown = true;
            buffer.close();
            pthread_join(mon, NULL);
            pthread_join(fc, NULL);
            return 1;
        }
    }

    if (preload_enabled) {
        if (pthread_create(&pre, NULL, preloader_thread, NULL) != 0) {
            cerr << "Could not create preloader thread" << endl;
            g_shutdown = true;
            buffer.close();
            pthread_join(mon, NULL);
            pthread_join(fc, NULL);

            if (policy_enabled)
                pthread_join(pol, NULL);

            return 1;
        }
    }

    if (pthread_create(&web, NULL, server_thread, NULL) != 0) {
        cerr << "Could not create server thread" << endl;
        g_shutdown = true;
        buffer.close();
        pthread_join(mon, NULL);
        pthread_join(fc, NULL);

        if (policy_enabled)
            pthread_join(pol, NULL);

        if (preload_enabled)
            pthread_join(pre, NULL);

        return 1;
    }

    while (!g_shutdown) {
        sleep(1);
    }

    cout << "Shutting down..." << endl;

    pthread_join(mon, NULL);

    buffer.close();

    pthread_join(fc, NULL);

    if (policy_enabled)
        pthread_join(pol, NULL);

    if (preload_enabled)
        pthread_join(pre, NULL);

    pthread_join(web, NULL);

    cout << "Shutdown clean. Dropped samples: "
         << buffer.drop_count() << endl;

    return 0;
}
