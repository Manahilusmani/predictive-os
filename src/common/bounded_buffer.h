#pragma once
#include <pthread.h>
#include "sample.h"

// Fixed-size buffer shared between threads.
// If it is full, the OLDEST sample is dropped and drops is increased.
class BoundedBuffer {
public:
    static const int CAP = 60;

    // Producer: add one sample (never blocks).
    void push(const Sample& s) {
        pthread_mutex_lock(&m);
        if (count == CAP) {              // full: drop oldest
            head = (head + 1) % CAP;
            count--;
            drops++;
        }
        data[(head + count) % CAP] = s;
        count++;
        pthread_cond_signal(&cv);        // wake a waiting consumer
        pthread_mutex_unlock(&m);
    }

    // Consumer: wait until a sample exists, then remove it.
    // Returns false when the buffer is closed and empty.
    bool pop(Sample& out) {
        pthread_mutex_lock(&m);
        while (count == 0 && !closed)
            pthread_cond_wait(&cv, &m);
        if (count == 0) {
            pthread_mutex_unlock(&m);
            return false;
        }
        out = data[head];
        head = (head + 1) % CAP;
        count--;
        pthread_mutex_unlock(&m);
        return true;
    }

    // Copy the newest n samples into out[] (oldest first), without removing.
    // Returns how many were copied. The forecaster will use this.
    int latest(Sample out[], int n) {
        pthread_mutex_lock(&m);
        if (n > count) n = count;
        for (int i = 0; i < n; i++)
            out[i] = data[(head + count - n + i) % CAP];
        pthread_mutex_unlock(&m);
        return n;
    }

    // Called at shutdown to wake waiting threads.
    void close() {
        pthread_mutex_lock(&m);
        closed = true;
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&m);
    }

    unsigned long long drop_count() {
        pthread_mutex_lock(&m);
        unsigned long long d = drops;
        pthread_mutex_unlock(&m);
        return d;
    }

private:
    Sample data[CAP];
    int head = 0;
    int count = 0;
    bool closed = false;
    unsigned long long drops = 0;
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
};