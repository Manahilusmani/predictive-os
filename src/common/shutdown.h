#pragma once
#include <signal.h>

// Set to 1 when Ctrl+C is pressed. All threads check this.
inline volatile sig_atomic_t g_shutdown = 0;

// Forecaster sets this. Preloader reads it.
// 1 = memory forecast is safe, preloading is allowed.
inline volatile sig_atomic_t g_forecast_safe = 1;

inline void on_signal(int) {
    g_shutdown = 1;
}

inline void install_signal_handlers() {
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
}