#pragma once
#include <string>
#include <vector>

struct PreloadEntry {
    int id;
    std::string app;
    int files;
    double sizeMB;
};

struct PreloadStats {
    int hits;
    int misses;
    int pending;                      // preload hui, abhi use nahi hui
    std::vector<PreloadEntry> log;
};

// Thread: predicted app ko khud preload karta hai.
void* preloader_thread(void* arg);

// Forecast safe ho tab app preload karo. Fail ho to reason bharta hai.
bool preload_request(const std::string& app, PreloadEntry& out, std::string& reason);

// User ne app khola: hit (true) ya miss (false) gino.
bool preload_launch(const std::string& app);

PreloadStats preload_stats();

// Next-app probabilities (predictor merge na ho to khali).
struct NextApp {
    std::string app;
    double p;
};
std::vector<NextApp> preload_next_apps();
