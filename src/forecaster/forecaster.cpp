


#include "forecaster.h"

#include <iostream>
#include <cmath>
#include <unistd.h>

#include "shutdown.h"
#include "../server/dashboard_api.h"
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <dirent.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <chrono>
#include <cstring>
using namespace std;


const double MEMORY_THRESHOLD = 15.0;
const double MIN_CONFIDENCE = 0.50;

const int FORECAST_SECONDS = 8;
const int MIN_SAMPLES = 10;
const int MAX_SAMPLES = 30;


// Linear regression se future memory predict karna
bool calculateForecast(
    Sample samples[],
    int count,
    double& predictedMB,
    double& r2
) {
    if (count < MIN_SAMPLES)
        return false;

    double sumX = 0;
    double sumY = 0;
    double sumXY = 0;
    double sumX2 = 0;

    for (int i = 0; i < count; i++) {
        double x = samples[i].number;
        double y = samples[i].mem_avail_kb / 1024.0;

        sumX += x;
        sumY += y;
        sumXY += x * y;
        sumX2 += x * x;
    }

    double denominator =
        count * sumX2 - sumX * sumX;

    if (fabs(denominator) < 0.000001)
        return false;

    double slope =
        (count * sumXY - sumX * sumY) / denominator;

    double intercept =
        (sumY - slope * sumX) / count;

    // 8 seconds ahead prediction
    double futureX =
        samples[count - 1].number + FORECAST_SECONDS;

    predictedMB = intercept + slope * futureX;

    // R-squared confidence calculate karna
    double meanY = sumY / count;
    double totalError = 0;
    double totalVariation = 0;

    for (int i = 0; i < count; i++) {
        double x = samples[i].number;
        double actual = samples[i].mem_avail_kb / 1024.0;
        double predicted = intercept + slope * x;

        totalError += pow(actual - predicted, 2);
        totalVariation += pow(actual - meanY, 2);
    }

    if (totalVariation < 0.000001)
        r2 = 0.0;
    else
        r2 = 1.0 - (totalError / totalVariation);

    if (r2 < 0) r2 = 0;
    if (r2 > 1) r2 = 1;

    return true;
}


// Forecaster background thread
void* forecaster_thread(void* arg) {

    ForecasterArgs* args =
        static_cast<ForecasterArgs*>(arg);

    cout << "[forecaster] Real forecaster started" << endl;

    Sample samples[MAX_SAMPLES];

    int lastSampleNumber = -1;

    while (!g_shutdown) {

        sleep(1);

        if (g_shutdown)
            break;

        // Latest samples copy karna
        int count = args->buffer->latest(
            samples, MAX_SAMPLES
        );

        if (count < MIN_SAMPLES)
            continue;

        int currentNumber =
            samples[count - 1].number;

        // Same sample dobara process nahi karna
        if (currentNumber == lastSampleNumber)
            continue;

        lastSampleNumber = currentNumber;

        double predictedMB = 0;
        double confidence = 0;

        if (!calculateForecast(
            samples,
            count,
            predictedMB,
            confidence
        )) {
            continue;
        }

        double totalMB =
            samples[count - 1].mem_total_kb / 1024.0;

        if (totalMB <= 0 ||
            !isfinite(predictedMB) ||
            predictedMB < 0) {
            continue;
        }

        double predictedPercent =
            (predictedMB / totalMB) * 100.0;

        // Shared forecast information update
        args->state->predicted_percent =
            predictedPercent;

        args->state->confidence =
            confidence;

        bool valid =
            confidence >= MIN_CONFIDENCE;

        args->state->valid = valid;

        // Low confidence par system safe assume nahi karega
        bool safe =
            valid && predictedPercent >= MEMORY_THRESHOLD;

        g_forecast_safe = safe;

        if (valid) {
            dashboard_set_predicted_mem(predictedMB);
        }

        cout << "[forecaster] Predicted available memory: "
             << predictedMB << " MB"
             << " | " << predictedPercent << "%"
             << " | R2: " << confidence
             << " | Status: ";

        if (!valid)
            cout << "LOW CONFIDENCE";
        else if (safe)
            cout << "SAFE";
        else
            cout << "NOT SAFE";

        cout << endl;

        if (!args->policy_enabled && !safe) {
            cout << "[policy] Policy disabled; no action taken."
                 << endl;
        }
    }

    cout << "[forecaster] Stopped" << endl;

    return nullptr;
}
// Information about a process whose priority was changed
struct ActivePriority {
    pid_t pid;
    int oldNice;
    string name;
    chrono::steady_clock::time_point restoreTime;
};


// Check whether a process must be protected
bool protectedProcess(const string& name, pid_t pid) {

    if (pid == getpid())
        return true;

    string n = name;

    transform(n.begin(), n.end(), n.begin(),
        [](unsigned char c) {
            return static_cast<char>(tolower(c));
        });

    const vector<string> protectedNames = {
        "bash",
        "zsh",
        "fish",
        "sh",
        "gnome-terminal",
        "konsole",
        "xfce4-terminal",
        "xterm",
        "firefox",
        "chrome",
        "chromium",
        "brave",
        "opera",
        "predictive_os"
    };

    for (const string& item : protectedNames) {
        if (n.find(item) != string::npos)
            return true;
    }

    return false;
}


// Find one eligible process belonging to current user
bool findEligibleProcess(
    pid_t& selectedPID,
    int& oldNice,
    string& selectedName
) {

    DIR* proc = opendir("/proc");

    if (!proc)
        return false;

    uid_t myUID = getuid();

    struct dirent* entry;

    while ((entry = readdir(proc)) != nullptr) {

        string folder = entry->d_name;

        if (folder.empty() ||
            !all_of(folder.begin(), folder.end(),
                [](unsigned char c) {
                    return isdigit(c);
                })) {
            continue;
        }

        pid_t pid;

        try {
            pid = stoi(folder);
        }
        catch (...) {
            continue;
        }

        if (pid <= 1 || pid == getpid())
            continue;

        string path = "/proc/" + folder + "/status";

        ifstream file(path);

        if (!file)
            continue;

        string line;
        string processName;
        uid_t processUID = static_cast<uid_t>(-1);

        while (getline(file, line)) {

            if (line.rfind("Name:", 0) == 0) {
                istringstream ss(line.substr(5));
                ss >> processName;
            }

            else if (line.rfind("Uid:", 0) == 0) {
                istringstream ss(line.substr(4));
                ss >> processUID;
                break;
            }
        }

        file.close();

        if (processName.empty() || processUID != myUID)
            continue;

        if (protectedProcess(processName, pid))
            continue;

        errno = 0;

        int currentNice = getpriority(PRIO_PROCESS, pid);

        if (errno != 0)
            continue;

        // Already low priority
        if (currentNice >= 10)
            continue;

        selectedPID = pid;
        oldNice = currentNice;
        selectedName = processName;

        closedir(proc);
        return true;
    }

    closedir(proc);
    return false;
}


// Policy background thread
void* policy_thread(void* arg) {

    PolicyArgs* args =
        static_cast<PolicyArgs*>(arg);

    cout << "[policy] Policy thread started" << endl;

    vector<ActivePriority> activeProcesses;

    auto lastAction =
        chrono::steady_clock::now()
        - chrono::seconds(15);

    while (!g_shutdown) {

        sleep(1);

        if (g_shutdown)
            break;

        auto now = chrono::steady_clock::now();

        // Restore priorities when 60 seconds pass
        // or when forecast becomes safe.
        for (auto it = activeProcesses.begin();
             it != activeProcesses.end();) {

            bool timeExpired = now >= it->restoreTime;
            bool forecastSafe = g_forecast_safe.load();

            if (timeExpired || forecastSafe) {

                errno = 0;

                int result = setpriority(
                    PRIO_PROCESS,
                    it->pid,
                    it->oldNice
                );

                if (result == 0) {

                    string message =
                        "Priority restored: " +
                        it->name +
                        " PID " +
                        to_string(it->pid);

                    cout << "[policy] " << message << endl;
                    dashboard_log_action(message);

                } else {

                    string message =
                        "Priority restoration FAILED: " +
                        it->name +
                        " PID " +
                        to_string(it->pid) +
                        " error: " +
                        string(strerror(errno));

                    cerr << "[policy] " << message << endl;
                    dashboard_log_action(message);
                }

                it = activeProcesses.erase(it);
            }
            else {
                ++it;
            }
        }

        // Policy disabled
        if (!args->policy_enabled)
            continue;

        // Check forecast validity and confidence
        if (!args->state->valid.load())
            continue;

        double confidence =
            args->state->confidence.load();

        double predictedPercent =
            args->state->predicted_percent.load();

        if (confidence < MIN_CONFIDENCE)
            continue;

        if (predictedPercent >= MEMORY_THRESHOLD)
            continue;

        // Read latest CPU sample
        Sample samples[1];

        int count = args->buffer->latest(samples, 1);

        if (count <= 0)
            continue;

        double cpuIdle = 100.0 - samples[0].cpu_pct;

        // At least 2 percent CPU must be idle
        if (cpuIdle < 2.0)
            continue;

        // Avoid applying too many actions
        if (chrono::duration_cast<chrono::seconds>(
                now - lastAction).count() < 15) {
            continue;
        }

        pid_t pid = 0;
        int oldNice = 0;
        string processName;

        if (!findEligibleProcess(pid, oldNice, processName)) {
            continue;
        }

// Dry-run mode: show the proposed action without changing priority
if (args->dry_run) {

    string message =
        "DRY RUN: Would adjust " +
        processName +
        " PID " +
        to_string(pid) +
        " nice " +
        to_string(oldNice) +
        " -> 10; forecast " +
        to_string(predictedPercent) +
        "%";

    cout << "[policy] " << message << endl;
    dashboard_log_action(message);

    lastAction = now;
    continue;
}

// Apply actual priority change only when dry-run is disabled
errno = 0;

if (setpriority(PRIO_PROCESS, pid, 10) == 0) {

    ActivePriority active;

    active.pid = pid;
    active.oldNice = oldNice;
    active.name = processName;
    active.restoreTime =
        chrono::steady_clock::now() + chrono::seconds(60);

    activeProcesses.push_back(active);

    string message =
        "Priority adjusted: " +
        processName +
        " PID " +
        to_string(pid) +
        " nice " +
        to_string(oldNice) +
        " -> 10; forecast " +
        to_string(predictedPercent) +
        "%";

    cout << "[policy] " << message << endl;
    dashboard_log_action(message);

    lastAction = now;

} else {

    string message =
        "Priority adjustment FAILED: " +
        processName +
        " PID " +
        to_string(pid) +
        " error: " +
        string(strerror(errno));

    cerr << "[policy] " << message << endl;
    dashboard_log_action(message);
}
}


// Restore any remaining priorities during shutdown
for (const auto& process : activeProcesses) {

    if (setpriority(
            PRIO_PROCESS,
            process.pid,
            process.oldNice
        ) == 0) {

        dashboard_log_action(
            "Priority restored during shutdown: " +
            process.name
        );

    } else {

        dashboard_log_action(
            "Priority restoration failed during shutdown: " +
            process.name
        );
    }
}




    cout << "[policy] Policy thread stopped" << endl;

    return nullptr;
}
