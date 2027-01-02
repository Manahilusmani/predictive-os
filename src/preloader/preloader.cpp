#include <iostream>
#include <sstream>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <dirent.h>
#include <cstdio>
#include <cstdlib>
#include "preloader.h"
#include "shutdown.h"
#include "../server/dashboard_api.h"

using namespace std;

// ---------- Tehreem ka predictor (uski file edit nahi karni) ----------
// "weak" ka matlab: predictor abhi merge na ho tab bhi build ho jata hai.
struct AppScore {                     // uski file wala same struct
    string app;
    double timeScore;
    double markovScore;
    double totalScore;
};
vector<AppScore> getCurrentPredictions() __attribute__((weak));
void loadHistoryFromFile() __attribute__((weak));
void generateSyntheticHistory() __attribute__((weak));
void* trackerThreadFunc(void*) __attribute__((weak));
extern pthread_mutex_t dbMutex __attribute__((weak));
extern volatile sig_atomic_t stopFlag __attribute__((weak));
extern string currentApp __attribute__((weak));

static const double MIN_PROBABILITY = 0.20;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static vector<PreloadEntry> g_log;
static vector<string> g_pending;
static int g_hits = 0, g_misses = 0;

// ---------- helpers ----------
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

// ek file page cache mein load karo, size (bytes) return karo.
// Kernel aik readahead() call mein bari file ka sirf thora hissa parhta hai,
// is liye 128 KB ke tukron mein call karte hain.
static long loadFile(const string& path) {
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return 0;
    off_t fileSize = lseek(fd, 0, SEEK_END);
    const off_t CHUNK = 128 * 1024;
    for (off_t off = 0; off < fileSize; off += CHUNK) {
        if (readahead(fd, off, CHUNK) != 0)
            posix_fadvise(fd, off, CHUNK, POSIX_FADV_WILLNEED);
    }
    close(fd);
    return fileSize > 0 ? (long)fileSize : 0;
}

// Firefox alag case hai: PATH wali "firefox" sirf launcher script ya snap ka
// link hai, aur libxul.so chalte waqt load hoti hai is liye ldd mein nahi aati.
// Is liye asal folder ka binary aur us ki saari .so files lete hain.
static vector<string> firefoxFiles() {
    const char* dirs[] = {
        "/snap/firefox/current/usr/lib/firefox",   // Ubuntu snap
        "/usr/lib/firefox",                        // deb package
        "/usr/lib64/firefox",
        "/opt/firefox"
    };
    for (size_t d = 0; d < sizeof(dirs) / sizeof(dirs[0]); d++) {
        string dir = dirs[d];
        if (access((dir + "/libxul.so").c_str(), R_OK) != 0) continue;

        vector<string> files;
        string exe = dir + "/firefox";
        if (access(exe.c_str(), X_OK) == 0) {
            files = findLibs(exe);              // system libraries
            files.insert(files.begin(), exe);
        }
        DIR* folder = opendir(dir.c_str());
        if (!folder) return files;
        struct dirent* entry;
        while ((entry = readdir(folder)) != NULL) {
            string name = entry->d_name;
            bool lib = name.size() > 3 && name.compare(name.size() - 3, 3, ".so") == 0;
            if (!lib && name != "omni.ja") continue;
            string full = dir + "/" + name;
            bool dup = false;
            for (size_t i = 0; i < files.size(); i++) if (files[i] == full) dup = true;
            if (!dup) files.push_back(full);
        }
        closedir(folder);
        return files;
    }
    return vector<string>();
}

// kisi app ki woh files jo cache mein leni hain
static vector<string> appFiles(const string& app) {
    if (app == "firefox") return firefoxFiles();
    vector<string> files;
    string exe = validName(app) ? findExecutable(app) : "";
    if (exe.empty()) return files;
    files = findLibs(exe);
    files.insert(files.begin(), exe);
    return files;
}

// xdotool active window na bata sake to predictor farzi (simulated) switches
// banata hai. Unhein hit/miss mein nahi ginna.
static bool realSwitchDetection() {
    char* args[] = {(char*)"xdotool", (char*)"getactivewindow",
                    (char*)"getwindowname", NULL};
    return !runCommand(args).empty();
}

bool preload_request(const string& app, PreloadEntry& e, string& reason) {
    e.id = 0; e.app = app; e.files = 0; e.sizeMB = 0;

    if (!g_forecast_safe) {
        reason = "forecast not safe, preload skipped";
        return false;
    }
    vector<string> files = appFiles(app);
    if (files.empty()) {
        reason = "app not found";
        return false;
    }

    long total = 0;
    for (size_t i = 0; i < files.size(); i++) {
        long s = loadFile(files[i]);
        if (s > 0) { total += s; e.files++; }
    }
    if (e.files == 0) {
        reason = "could not read app";
        return false;
    }
    e.sizeMB = total / (1024.0 * 1024.0);

    pthread_mutex_lock(&g_lock);
    e.id = (int)g_log.size() + 1;
    g_log.push_back(e);
    bool waiting = false;
    for (size_t i = 0; i < g_pending.size(); i++)
        if (g_pending[i] == app) waiting = true;
    if (!waiting) g_pending.push_back(app);
    pthread_mutex_unlock(&g_lock);

    // preload log: app name, file count, size MB
    FILE* f = fopen("preload.log", "a");
    if (f) {
        fprintf(f, "[#%d] app=%s files=%d size=%.2f MB\n", e.id, app.c_str(), e.files, e.sizeMB);
        fclose(f);
    }
    char msg[160];
    snprintf(msg, sizeof(msg), "preloaded %s (%d files, %.2f MB)", app.c_str(), e.files, e.sizeMB);
    cout << "[preloader] " << msg << endl;
    dashboard_log_action(msg);
    return true;
}

bool preload_launch(const string& app) {
    bool hit = false;
    pthread_mutex_lock(&g_lock);
    for (size_t i = 0; i < g_pending.size(); i++) {
        if (g_pending[i] == app) { g_pending.erase(g_pending.begin() + i); hit = true; break; }
    }
    if (hit) g_hits++; else g_misses++;
    pthread_mutex_unlock(&g_lock);
    return hit;
}

PreloadStats preload_stats() {
    PreloadStats s;
    pthread_mutex_lock(&g_lock);
    s.hits = g_hits;
    s.misses = g_misses;
    s.pending = (int)g_pending.size();
    s.log = g_log;
    pthread_mutex_unlock(&g_lock);
    return s;
}

// predictor ke naam ko asal Ubuntu command mein badlo
static string toExecutable(const string& app) {
    if (app == "browser") return "firefox";
    if (app == "terminal") return "gnome-terminal";
    if (app == "editor") return "soffice";
    if (app == "media") return "vlc";
    return app;
}

static bool predictorAvailable() {
    return getCurrentPredictions && &dbMutex;
}

std::vector<NextApp> preload_next_apps() {
    vector<NextApp> out;
    if (!predictorAvailable()) return out;
    pthread_mutex_lock(&dbMutex);
    vector<AppScore> preds = getCurrentPredictions();
    pthread_mutex_unlock(&dbMutex);
    for (size_t i = 0; i < preds.size() && i < 5; i++) {
        NextApp n;
        n.app = preds[i].app;
        n.p = preds[i].totalScore;
        out.push_back(n);
    }
    return out;
}

void* preloader_thread(void*) {
    cout << "[preloader] started" << endl;

    pthread_t tracker;
    bool tracking = false;
    if (predictorAvailable() && loadHistoryFromFile && trackerThreadFunc
        && &stopFlag && &currentApp) {
        if (access("usage_history.txt", F_OK) != 0 && generateSyntheticHistory) {
    generateSyntheticHistory();
} else {
    loadHistoryFromFile();
}
        tracking = pthread_create(&tracker, NULL, trackerThreadFunc, NULL) == 0;
    } else {
        cout << "[preloader] predictor not linked, auto preload off" << endl;
    }

    string lastApp, lastTried;
    bool wasSafe = true;
    while (!g_shutdown) {
        sleep(1);
        if (g_shutdown) break;

        bool safe = g_forecast_safe;
        if (safe != wasSafe)
            dashboard_log_action(safe ? "forecast safe, preloading allowed"
                                      : "forecast not safe, preloading paused");
        wasSafe = safe;
        if (!tracking) continue;

        pthread_mutex_lock(&dbMutex);
        string now = currentApp;
        pthread_mutex_unlock(&dbMutex);
        if (now == lastApp) continue;          // app change hone par hi kaam

        if (!lastApp.empty()) {
            if (realSwitchDetection())
                preload_launch(toExecutable(now));
            else
                dashboard_log_action("simulated switch to " + now + ", not counted");
        }
        lastApp = now;

        vector<NextApp> next = preload_next_apps();
        if (next.empty() || next[0].p < MIN_PROBABILITY) continue;
        string target = toExecutable(next[0].app);
        if (target == toExecutable(now)) continue;

        PreloadEntry e;
        string reason;
        if (!preload_request(target, e, reason) && target != lastTried) {
            dashboard_log_action(target + ": " + reason);
            lastTried = target;
        }
    }

    if (tracking) {
        stopFlag = 1;
        pthread_join(tracker, NULL);
    }
    cout << "[preloader] stopped" << endl;
    return NULL;
}
