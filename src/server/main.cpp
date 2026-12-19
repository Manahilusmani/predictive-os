#include <iostream>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>
#include <sstream>
#include <fcntl.h>
#include "httplib.h"
#include <nlohmann/json.hpp>

using namespace std;
using json = nlohmann::json;

// ===== Shared data (ek hi mutex) =====
struct PreloadEntry {
    int id;
    string app;
    int files;
    double sizeMB;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static vector<PreloadEntry> g_preloadLog;
static vector<string> g_pending;   // preload hui, abhi use nahi hui
static int g_hits = 0, g_misses = 0;
static double g_cpu = 0, g_memUsed = 0, g_memAvailMB = 0;
static double g_majFault = 0, g_swapIn = 0, g_swapOut = 0, g_psi = 0;
static httplib::Server* g_svr = NULL;
static volatile sig_atomic_t g_running = 1;

// ===== PRELOADER =====

// fork + pipe + exec se command chalao, output string mein lo
static string runCommand(char* const argv[]) {
    string out;
    int fd[2];
    if (pipe(fd) < 0) return out;
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return out; }
    if (pid == 0) {
        close(fd[0]);
        dup2(fd[1], STDOUT_FILENO);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) dup2(dn, STDERR_FILENO);
        close(fd[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fd[1]);
    char buf[512];
    ssize_t n;
    while ((n = read(fd[0], buf, sizeof(buf))) > 0) out.append(buf, n);
    close(fd[0]);
    waitpid(pid, NULL, 0);
    return out;
}

// app ka naam sirf safe characters ka ho
static bool validName(const string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

// PATH mein executable dhoondo
static string findExecutable(const string& app) {
    const char* pathEnv = getenv("PATH");
    if (!pathEnv) return "";
    istringstream ps(pathEnv);
    string dir;
    while (getline(ps, dir, ':')) {
        string full = dir + "/" + app;
        if (access(full.c_str(), X_OK) == 0) {
            char* real = realpath(full.c_str(), NULL);
            if (!real) return "";
            string r(real);
            free(real);
            return r;
        }
    }
    return "";
}

// ldd ke output se shared libraries ke paths
static vector<string> findLibs(const string& exe) {
    vector<string> libs;
    char* args[3];
    args[0] = (char*)"ldd";
    args[1] = (char*)exe.c_str();
    args[2] = NULL;
    istringstream in(runCommand(args));
    string line;
    while (getline(in, line)) {
        string path;
        size_t arrow = line.find("=>");
        istringstream ls(arrow != string::npos ? line.substr(arrow + 2) : line);
        ls >> path;
        if (path.empty() || path[0] != '/') continue;
        bool dup = false;
        for (size_t i = 0; i < libs.size(); i++) if (libs[i] == path) dup = true;
        if (!dup) libs.push_back(path);
    }
    return libs;
}

// ek file page cache mein load karo, size (bytes) return karo
static long loadFile(const string& path) {
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return 0;
    off_t fileSize = lseek(fd, 0, SEEK_END);
    if (fileSize > 0) {
        posix_fadvise(fd, 0, 0, POSIX_FADV_WILLNEED);
        readahead(fd, 0, (size_t)fileSize);
    }
    close(fd);
    return (long)fileSize;
}

// main preload function: app preload karo aur log banao
static PreloadEntry preloadApp(const string& app) {
    PreloadEntry e;
    e.id = 0; e.app = app; e.files = 0; e.sizeMB = 0;
    if (!validName(app)) return e;
    string exe = findExecutable(app);
    if (exe.empty()) return e;

    vector<string> files = findLibs(exe);
    files.insert(files.begin(), exe);

    long total = 0;
    for (size_t i = 0; i < files.size(); i++) {
        long s = loadFile(files[i]);
        if (s > 0) { total += s; e.files++; }
    }
    e.sizeMB = total / (1024.0 * 1024.0);

    pthread_mutex_lock(&g_lock);
    e.id = (int)g_preloadLog.size() + 1;
    g_preloadLog.push_back(e);
    pthread_mutex_unlock(&g_lock);

    // preload log: app name, file count, size MB
    FILE* f = fopen("preload.log", "a");
    if (f) {
        fprintf(f, "[#%d] app=%s files=%d size=%.2f MB\n", e.id, app.c_str(), e.files, e.sizeMB);
        fclose(f);
    }
    cout << "[preload] " << app << " files=" << e.files
         << " size=" << e.sizeMB << " MB" << endl;
    return e;
}

// ===== METRICS SAMPLER =====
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
    while (g_running) {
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

static void onSignal(int) {
    g_running = 0;
    if (g_svr) g_svr->stop();
}

// ===== HTTP SERVER =====
int main() {
    // har run par purana preload.log saaf
    FILE* lf = fopen("preload.log", "w");
    if (lf) fclose(lf);

    pthread_t tid;
    pthread_create(&tid, NULL, samplerThread, NULL);

    httplib::Server svr;
    g_svr = &svr;
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);

    svr.set_mount_point("/", "./public");

    // JSON endpoint
    svr.Get("/api/metrics", [](const httplib::Request&, httplib::Response& res) {
        json j;
        pthread_mutex_lock(&g_lock);
        j["cpu"] = g_cpu;
        j["mem_used_pct"] = g_memUsed;
        j["mem_avail_mb"] = g_memAvailMB;
        j["major_faults"] = g_majFault;
        j["swap_in"] = g_swapIn;
        j["swap_out"] = g_swapOut;
        j["pressure"] = g_psi;
        j["hits"] = g_hits;
        j["misses"] = g_misses;
        j["pending_waste"] = (int)g_pending.size();
        j["preloads"] = json::array();
        for (size_t i = 0; i < g_preloadLog.size(); i++) {
            j["preloads"].push_back(json{{"id", g_preloadLog[i].id},
                                         {"app", g_preloadLog[i].app},
                                         {"files", g_preloadLog[i].files},
                                         {"size_mb", g_preloadLog[i].sizeMB}});
        }
        pthread_mutex_unlock(&g_lock);
        // teammates ke modules in ko baad mein bharen ge
        j["predicted_mem_pct"] = nullptr;
        j["next_app"] = json::array();
        j["actions"] = json::array();
        res.set_content(j.dump(), "application/json");
    });

    // app preload karo (sirf tab jab memory safe ho)
    svr.Get("/api/preload", [](const httplib::Request& req, httplib::Response& res) {
        string app = req.get_param_value("app");
        json j;
        pthread_mutex_lock(&g_lock);
        double avail = g_memAvailMB;
        pthread_mutex_unlock(&g_lock);
        if (avail < 100 && avail > 0) {
            j["ok"] = false; j["reason"] = "memory low, preload skipped";
        } else {
            PreloadEntry e = preloadApp(app);
            if (e.files == 0) {
                j["ok"] = false; j["reason"] = "app not found";
            } else {
                pthread_mutex_lock(&g_lock);
                g_pending.push_back(app);
                pthread_mutex_unlock(&g_lock);
                j["ok"] = true; j["files"] = e.files; j["size_mb"] = e.sizeMB;
            }
        }
        res.set_content(j.dump(), "application/json");
    });

    // user ne app khola: hit ya miss gino
    svr.Get("/api/launch", [](const httplib::Request& req, httplib::Response& res) {
        string app = req.get_param_value("app");
        bool hit = false;
        pthread_mutex_lock(&g_lock);
        for (size_t i = 0; i < g_pending.size(); i++) {
            if (g_pending[i] == app) { g_pending.erase(g_pending.begin() + i); hit = true; break; }
        }
        if (hit) g_hits++; else g_misses++;
        pthread_mutex_unlock(&g_lock);
        json j; j["hit"] = hit;
        res.set_content(j.dump(), "application/json");
    });

    cout << "Dashboard: http://localhost:8080  (Ctrl+C to stop)" << endl;
    svr.listen("0.0.0.0", 8080);

    g_running = 0;
    pthread_join(tid, NULL);
    return 0;
}
