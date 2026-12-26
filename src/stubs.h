#pragma once
#include "bounded_buffer.h"

struct StubArgs {
    BoundedBuffer* buffer;
    bool policy_enabled;
};

// Temporary threads. Amna's real module will replace them.
void* fake_forecaster_thread(void* arg);
