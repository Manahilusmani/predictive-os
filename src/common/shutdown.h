#pragma once
#include <atomic>
#include <csignal>

// Global flags shared by all threads.
inline std::atomic<bool> g_shutdown{false};

// Written by the forecaster/policy, read by the preloader.
// true  = memory forecast is safe, preloading allowed.
inline std::atomic<bool> g_forecast_safe{true};

inline void handle_signal(int) { g_shutdown.store(true); }

inline void install_signal_handlers() {
    std::signal(SIGINT,  handle_signal);
    std::signal(SIGTERM, handle_signal);
}