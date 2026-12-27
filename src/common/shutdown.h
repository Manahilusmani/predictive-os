
#pragma once
#include <atomic>
#include <signal.h>

inline std::atomic<bool> g_shutdown{false};
inline std::atomic<bool> g_forecast_safe{true};

inline void on_signal(int) {
    g_shutdown = true;
}

inline void install_signal_handlers() {
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
}


