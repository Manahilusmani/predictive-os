#pragma once
#include <vector>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <atomic>
#include <cstdint>

// Fixed-size ring buffer. When full, the OLDEST item is dropped
// and drop_count is incremented (producer never blocks).
template <typename T>
class BoundedBuffer {
public:
    explicit BoundedBuffer(size_t capacity)
        : buf_(capacity), cap_(capacity) {}

    void push(const T& item) {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (count_ == cap_) {          // full: drop oldest
                head_ = (head_ + 1) % cap_;
                --count_;
                ++drops_;
            }
            buf_[(head_ + count_) % cap_] = item;
            ++count_;
        }
        cv_.notify_one();
    }

    // Waits up to 'timeout'. Returns false on timeout or shutdown.
    bool pop(T& out, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lk(m_);
        if (!cv_.wait_for(lk, timeout,
                          [&] { return count_ > 0 || closed_; }))
            return false;
        if (count_ == 0) return false;
        out = buf_[head_];
        head_ = (head_ + 1) % cap_;
        --count_;
        return true;
    }

    // Copy of the newest n items (oldest first). Does not remove them.
    std::vector<T> latest(size_t n) {
        std::lock_guard<std::mutex> lk(m_);
        if (n > count_) n = count_;
        std::vector<T> v;
        v.reserve(n);
        for (size_t i = count_ - n; i < count_; ++i)
            v.push_back(buf_[(head_ + i) % cap_]);
        return v;
    }

    void close() {                          // wake all waiters at shutdown
        { std::lock_guard<std::mutex> lk(m_); closed_ = true; }
        cv_.notify_all();
    }

    uint64_t drop_count() {
        std::lock_guard<std::mutex> lk(m_);
        return drops_;
    }

private:
    std::vector<T> buf_;
    size_t cap_;
    size_t head_ = 0;
    size_t count_ = 0;
    uint64_t drops_ = 0;
    bool closed_ = false;
    std::mutex m_;
    std::condition_variable cv_;
};