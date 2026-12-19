#pragma once
#include "bounded_buffer.h"

struct MonitorArgs {
    BoundedBuffer* buffer;
};

// Thread function: pthread_create(&tid, NULL, monitor_thread, &args);
void* monitor_thread(void* arg);