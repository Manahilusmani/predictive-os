#pragma once

#include <atomic>
#include "bounded_buffer.h"

// Shared forecast information
struct ForecastState {
    std::atomic<double> predicted_percent{100.0};
    std::atomic<double> confidence{0.0};
    std::atomic<bool> valid{false};
};

// Forecaster thread arguments
struct ForecasterArgs {
    BoundedBuffer* buffer;
    ForecastState* state;
    bool policy_enabled;
};

// Policy thread arguments
struct PolicyArgs {
    BoundedBuffer* buffer;
    ForecastState* state;
    bool policy_enabled;
    bool dry_run;
};

// Thread functions
void* forecaster_thread(void* arg);
void* policy_thread(void* arg);
