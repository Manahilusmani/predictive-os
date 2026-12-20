#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <cmath>
#include <unistd.h>
#include <dirent.h>
#include <sys/resource.h>
#include <sstream>
#include <chrono>
#include <thread>

using namespace std;

// Process class
class Process {
public:
    int pid;
    int niceValue;
    string name;
};

vector<double> samples;

double totalMemory = 0;
double predictedMemory = 0;
double r2 = 0;

// Read available memory
double getMemory() {

    ifstream file("/proc/meminfo");

    string key, unit;
    double value;

    while (file >> key >> value >> unit) {

        if (key == "MemAvailable:") {
            return value / 1024.0;
        }
    }

    return 0;
}

// Memory prediction
void forecastMemory() {

    int n = samples.size();

    double sumX = 0, sumY = 0;
    double sumXY = 0, sumXX = 0;

    for (int i = 0; i < n; i++) {

        sumX += i;
        sumY += samples[i];

        sumXY += i * samples[i];
        sumXX += i * i;
    }

    double slope =
        (n * sumXY - sumX * sumY) /
        (n * sumXX - sumX * sumX);

    double intercept = (sumY - slope * sumX) / n;

    predictedMemory = intercept + slope * (n - 1 + 8);

    double mean = sumY / n;

    double ssTotal = 0;
    double ssError = 0;

    for (int i = 0; i < n; i++) {

        double predicted = intercept + slope * i;

        ssTotal += pow(samples[i] - mean, 2);

        ssError += pow(samples[i] - predicted, 2);
    }

    if (ssTotal == 0)
        r2 = 0;
    else
        r2 = 1 - (ssError / ssTotal);
}

// Check protected processes
bool protectedProcess(string name, int pid) {

    if (pid == getpid())
        return true;

    if (name.find("bash") != string::npos ||
        name.find("gnome-terminal") != string::npos ||
        name.find("firefox") != string::npos ||
        name.find("chrome") != string::npos) {

        return true;
    }

    return false;
}

// Get process information
vector<Process> getProcesses() {

    vector<Process> processes;

    DIR* directory = opendir("/proc");

    if (!directory)
        return processes;

    struct dirent* entry;

    while ((entry = readdir(directory)) != NULL) {

        string folder = entry->d_name;

        if (folder.empty() ||
            folder.find_first_not_of("0123456789") != string::npos)
            continue;

        int pid = stoi(folder);

        string path = "/proc/" + folder + "/status";

        ifstream file(path);

        string line, name;
        int uid = -1;

        while (getline(file, line)) {

            if (line.find("Name:") == 0)
                name = line.substr(6);

            if (line.find("Uid:") == 0) {

                stringstream ss(line.substr(5));
                ss >> uid;
            }
        }

        if (uid != getuid())
            continue;

        if (protectedProcess(name, pid))
            continue;

        int oldNice = getpriority(PRIO_PROCESS, pid);

        Process p;

        p.pid = pid;
        p.niceValue = oldNice;
        p.name = name;

        processes.push_back(p);
    }

    closedir(directory);

    return processes;
}

// Policy action
void policyAction(bool apply) {

    double memoryPercent =
        (predictedMemory / totalMemory) * 100;

    cout << "\nPredicted Available Memory: "
         << predictedMemory << " MB\n";

    cout << "Memory Percentage: "
         << memoryPercent << "%\n";

    cout << "R2 Confidence: " << r2 << endl;

    if (r2 < 0.5) {

        cout << "Low prediction confidence. No action.\n";
        return;
    }

    if (memoryPercent >= 15) {

        cout << "Memory is safe. No action required.\n";
        return;
    }

    cout << "Memory shortage predicted!\n";

    vector<Process> processes = getProcesses();

    for (auto p : processes) {

        cout << "Eligible candidate: "
             << p.name << " PID: " << p.pid << endl;

        if (!apply) {

            cout << "Dry run: priority not changed.\n";
            continue;
        }

        if (setpriority(PRIO_PROCESS, p.pid, 10) == 0) {

            cout << "Priority changed to 10.\n";

            this_thread::sleep_for(chrono::seconds(60));

            setpriority(PRIO_PROCESS, p.pid, p.niceValue);

            cout << "Original priority restored.\n";
        }
    }
}

// Main function
int main(int argc, char* argv[]) {

    bool apply = (argc > 1 &&
                  string(argv[1]) == "--apply");

    cout << "Predictive OS - Memory Forecaster\n";

    ifstream file("/proc/meminfo");

    string key, unit;
    double value;

    while (file >> key >> value >> unit) {

        if (key == "MemTotal:") {

            totalMemory = value / 1024.0;
            break;
        }
    }

    if (totalMemory <= 0) {

        cout << "Unable to read memory information.\n";
        return 1;
    }

    cout << "Collecting memory samples...\n";

    for (int i = 0; i < 10; i++) {

        double memory = getMemory();

        samples.push_back(memory);

        cout << "Sample " << i + 1
             << ": " << memory << " MB\n";

        if (i < 9)
            this_thread::sleep_for(chrono::seconds(1));
    }

    forecastMemory();

    policyAction(apply);

    return 0;
}
