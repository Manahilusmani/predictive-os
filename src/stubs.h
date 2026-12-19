#pragma once
#include "bounded_buffer.h"

struct StubArgs {
    BoundedBuffer* buffer;
    bool policy_enabled;
};

// Temporary threads. Amna and Fakheema's real modules will replace them.
void* fake_forecaster_thread(void* arg);
void* fake_preloader_thread(void* arg);