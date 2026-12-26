#include <iostream>
#include <pthread.h>
#include <unistd.h>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>
#include "httplib.h"
#include <nlohmann/json.hpp>
#include "server.h"
#include "dashboard_api.h"
#include "../preloader/preloader.h"
#include "shutdown.h"

using namespace std;
using json = nlohmann::json;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static double g_cpu = 0, g_memUsed = 0, g_memAvailMB = 0;
static double g_majFault = 0, g_swapIn = 0, g_swapOut = 0, g_psi = 0;
static double g_predictedAvailMB = -1;        // -1 = abhi data nahi
static vector<string> g_actions;
static std::atomic<bool> g_running{true};

void dashboard_set_predicted_mem(double predictedAvailMB) {
    pthread_mutex_lock(&g_lock);
    g_predictedAvailMB = predictedAvailMB;
    pthread_mutex_unlock(&g_lock);
}

void dashboard_log_action(const string& text) {
    char stamp[16];
    time_t t = time(NULL);
    tm local;
    localtime_r(&t, &local);
    strftime(stamp, sizeof(stamp), "%H:%M:%S ", &local);

    pthread_mutex_lock(&g_lock);
    g_actions.push_back(stamp + text);
    if (g_actions.size() > 50) g_actions.erase(g_actions.begin());
    pthread_mutex_unlock(&g_lock);
}

// ---------- metrics sampler ----------
static bool readCpu(unsigned long long& busy, unsigned long long& total) {
    FILE* f = fopen("/proc/stat", "r");
    if (!f) return false;
    unsigned long long u, n, s, i, w, irq, sirq, st;
    int r = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &u, &n, &s, &i, &w, &irq, &sirq, &st);
    fclose(f);
    if (r < 8) return false;
    total = u + n + s + i + w + irq + sirq + st;
    busy = total - (i + w);
    return true;
}

static void readMem(double& usedPct, double& availMB) {
    FILE* f = fopen("/proc/meminfo", "r");
    if (!f) return;
    char line[256];
    unsigned long long total = 0, avail = 0, v;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "MemTotal: %llu kB", &v) == 1) total = v;
        if (sscanf(line, "MemAvailable: %llu kB", &v) == 1) avail = v;
    }
    fclose(f);
    if (total > 0) usedPct = 100.0 * (total - avail) / total;
    availMB = avail / 1024.0;
}

static void readVm(unsigned long long& maj, unsigned long long& swin, unsigned long long& swout) {
    FILE* f = fopen("/proc/vmstat", "r");
    if (!f) return;
    char line[256];
    unsigned long long v;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "pgmajfault %llu", &v) == 1) maj = v;
        if (sscanf(line, "pswpin %llu", &v) == 1) swin = v;
        if (sscanf(line, "pswpout %llu", &v) == 1) swout = v;
    }
    fclose(f);
}

static double readPsi() {
    FILE* f = fopen("/proc/pressure/memory", "r");
    if (!f) return 0;
    char line[256];
    double v = 0;
    if (fgets(line, sizeof(line), f)) sscanf(line, "some avg10=%lf", &v);
    fclose(f);
    return v;
}

static void* samplerThread(void*) {
    unsigned long long pb = 0, pt = 0, pm = 0, pi = 0, po = 0;
    readCpu(pb, pt);
    readVm(pm, pi, po);
    while (!g_shutdown && g_running) {
        sleep(1);
        unsigned long long b = pb, t = pt, m = pm, i = pi, o = po;
        double used = 0, avail = 0, cpu = 0;
        if (readCpu(b, t) && t > pt) cpu = 100.0 * (b - pb) / (t - pt);
        pb = b; pt = t;
        readMem(used, avail);
        readVm(m, i, o);
        double psi = readPsi();

        pthread_mutex_lock(&g_lock);
        g_cpu = cpu;
        g_memUsed = used;
        g_memAvailMB = avail;
        g_majFault = (double)(m - pm);
        g_swapIn = (double)(i - pi);
        g_swapOut = (double)(o - po);
        g_psi = psi;
        pthread_mutex_unlock(&g_lock);
        pm = m; pi = i; po = o;
    }
    return NULL;
}

// ---------- HTTP server ----------
static string metricsJson() {
    PreloadStats st = preload_stats();
    vector<NextApp> next = preload_next_apps();

    json j;
    j["preloads"] = json::array();
    for (size_t i = 0; i < st.log.size(); i++)
        j["preloads"].push_back(json{{"id", st.log[i].id}, {"app", st.log[i].app},
                                     {"files", st.log[i].files}, {"size_mb", st.log[i].sizeMB}});
    j["next_app"] = json::array();
    for (size_t i = 0; i < next.size(); i++)
        j["next_app"].push_back(json{{"app", next[i].app}, {"p", next[i].p}});
    j["hits"] = st.hits;
    j["misses"] = st.misses;
    j["pending_waste"] = st.pending;

    pthread_mutex_lock(&g_lock);
    j["cpu"] = g_cpu;
    j["mem_used_pct"] = g_memUsed;
    j["mem_avail_mb"] = g_memAvailMB;
    j["major_faults"] = g_majFault;
    j["swap_in"] = g_swapIn;
    j["swap_out"] = g_swapOut;
    j["pressure"] = g_psi;
    j["actions"] = g_actions;
    j["predicted_mem_pct"] = nullptr;
    double total = g_memUsed < 100 ? g_memAvailMB / (1 - g_memUsed / 100) : 0;
    if (g_predictedAvailMB >= 0 && total > 0)
        j["predicted_mem_pct"] = 100.0 * (total - g_predictedAvailMB) / total;
    pthread_mutex_unlock(&g_lock);
    return j.dump();
}

void* server_thread(void*) {
    httplib::Server svr;

    // program kis folder se chala hai, us ke mutabiq public dhoondo
    if (!svr.set_mount_point("/", "./src/server/public")
        && !svr.set_mount_point("/", "../src/server/public")
        && !svr.set_mount_point("/", "./public"))
        cerr << "[server] public folder not found" << endl;

    svr.Get("/api/metrics", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(metricsJson(), "application/json");
    });

    svr.Get("/api/preload", [](const httplib::Request& req, httplib::Response& res) {
        PreloadEntry e;
        string reason;
        json j;
        if (preload_request(req.get_param_value("app"), e, reason)) {
            j["ok"] = true; j["files"] = e.files; j["size_mb"] = e.sizeMB;
        } else {
            j["ok"] = false; j["reason"] = reason;
        }
        res.set_content(j.dump(), "application/json");
    });

    svr.Get("/api/launch", [](const httplib::Request& req, httplib::Response& res) {
        json j;
        j["hit"] = preload_launch(req.get_param_value("app"));
        res.set_content(j.dump(), "application/json");
    });

    if (!svr.bind_to_port("127.0.0.1", 8080)) {
        cerr << "[server] port 8080 busy" << endl;
        return NULL;
    }
    pthread_t sampler, listener;
    pthread_create(&sampler, NULL, samplerThread, NULL);
    pthread_create(&listener, NULL, [](void* p) -> void* {
        ((httplib::Server*)p)->listen_after_bind();
        return NULL;
    }, &svr);
    cout << "Dashboard: http://localhost:8080  (Ctrl+C to stop)" << endl;

    while (!g_shutdown) sleep(1);

    svr.stop();
    g_running = false;
    pthread_join(listener, NULL);
    pthread_join(sampler, NULL);
    return NULL;
}
