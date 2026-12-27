#include <iostream>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>    // fork, exec, pipe, read, dup2, sleep
#include <signal.h>    // kill, sigaction, SIGTERM, SIGKILL, SIGCHLD
#include <cerrno>      // errno
#include <cstdlib>     // atoi, rand, srand
#include <cstdio>      // perror, popen, pclose, fopen, fprintf, fclose, fgets
#include <string>
#include <vector>
#include <sstream>     // to split the command into words
#include <ctime>
#include <fstream>

using namespace std;

// ========================
// Data Structures
// ========================
struct UsageRecord {
    string app;
    int dayType;       // 0 = Weekday, 1 = Weekend
    int hour;          // 0..23
    long timestamp;    // simple monotonic counter / seconds
    string prevApp;
};

struct AppScore {
    string app;
    double timeScore;
    double markovScore;
    double totalScore;
};

// ========================
// Global Shared State
// ========================
vector<UsageRecord> usageDB;
vector<string> knownApps;
string currentApp = "code";
string previousApp = "terminal";
volatile sig_atomic_t stopFlag = 0;

pthread_mutex_t dbMutex = PTHREAD_MUTEX_INITIALIZER;

const char* DB_FILE = "usage_history.txt";

// Signal handler for Ctrl+C (SIGINT) or SIGTERM
void handleSignal(int sig) {
    (void)sig;
    stopFlag = 1;
}

// Helper: check if app is already in knownApps
void registerApp(const string& app) {
    for (size_t i = 0; i < knownApps.size(); i++) {
        if (knownApps[i] == app) return;
    }
    knownApps.push_back(app);
}

// Helper: run a shell command and read first line of output using pipe/fork/exec
string getActiveAppX11() {
    int pipefd[2];
    if (pipe(pipefd) == -1) {
        return "";
    }

    pid_t pid = fork();
    if (pid == -1) {
        close(pipefd[0]);
        close(pipefd[1]);
        return "";
    }

    if (pid == 0) {
        // Child: redirect stdout to pipe and run xdotool
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        execlp("xdotool", "xdotool", "getactivewindow", "getwindowname", (char*)NULL);
        _exit(127);
    }

    // Parent: read output
    close(pipefd[1]);
    char buffer[256];
    string output = "";
    ssize_t n = read(pipefd[0], buffer, sizeof(buffer) - 1);
    if (n > 0) {
        buffer[n] = '\0';
        output = string(buffer);
    }
    close(pipefd[0]);

    int status = 0;
    waitpid(pid, &status, 0);

    if (status != 0 || output.empty()) {
        return "";
    }

    // Remove trailing newline
    while (!output.empty() && (output[output.size() - 1] == '\n' || output[output.size() - 1] == '\r')) {
        output.erase(output.size() - 1);
    }

    // Simple normalization to known app names
    if (output.find("Chrome") != string::npos || output.find("Firefox") != string::npos) return "browser";
    if (output.find("Visual Studio") != string::npos || output.find("Code") != string::npos) return "code";
    if (output.find("Terminal") != string::npos || output.find("bash") != string::npos) return "terminal";
    if (output.find("LibreOffice") != string::npos || output.find("Writer") != string::npos) return "editor";

    // Otherwise return first word
    stringstream ss(output);
    string firstWord;
    ss >> firstWord;
    return firstWord;
}

// ========================
// Save & Load Usage DB
// ========================
void saveRecordToFile(const UsageRecord& rec) {
    FILE* fp = fopen(DB_FILE, "a");
    if (!fp) {
        perror("fopen");
        return;
    }
    fprintf(fp, "%s %d %d %ld %s\n",
            rec.app.c_str(), rec.dayType, rec.hour, rec.timestamp, rec.prevApp.c_str());
    fclose(fp);
}

void loadHistoryFromFile() {
    ifstream inFile(DB_FILE);
    if (!inFile.is_open()) return;
    usageDB.clear();
    UsageRecord rec;
    while (inFile >> rec.app >> rec.dayType >> rec.hour >> rec.timestamp >> rec.prevApp) {
        registerApp(rec.app);
        registerApp(rec.prevApp);
        usageDB.push_back(rec);
    }
    inFile.close();
}

void generateSyntheticHistory() {
    FILE* fp = fopen(DB_FILE, "w");
    if (!fp) {
        perror("fopen");
        return;
    }
    fclose(fp);

    usageDB.clear();
    knownApps.clear();

    // Realistic workflow patterns:
    // Morning (9-12): terminal -> code -> browser
    // Afternoon (13-17): browser -> editor -> terminal
    // Evening (18-22): browser -> code -> media
    string apps[] = {"terminal", "code", "browser", "editor", "media"};
    for (int i = 0; i < 5; i++) registerApp(apps[i]);

    long ts = 1000;
    string prev = "terminal";

    for (int i = 0; i < 120; i++) {
        int dayType = (i % 7 >= 5) ? 1 : 0; // 0 = Weekday, 1 = Weekend
        int hour = 9 + (i % 12);
        string nextApp;

        int r = rand() % 100;
        if (prev == "terminal") {
            nextApp = (r < 65) ? "code" : ((r < 90) ? "browser" : "editor");
        } else if (prev == "code") {
            nextApp = (r < 60) ? "browser" : ((r < 85) ? "terminal" : "editor");
        } else if (prev == "browser") {
            nextApp = (r < 50) ? "code" : ((r < 80) ? "editor" : "media");
        } else if (prev == "editor") {
            nextApp = (r < 60) ? "browser" : "terminal";
        } else {
            nextApp = (r < 70) ? "browser" : "terminal";
        }

        UsageRecord rec;
        rec.app = nextApp;
        rec.dayType = dayType;
        rec.hour = hour;
        rec.timestamp = ts++;
        rec.prevApp = prev;

        usageDB.push_back(rec);
        saveRecordToFile(rec);
        prev = nextApp;
    }

    cout << "[Generator] Created " << usageDB.size()
         << " synthetic usage records in " << DB_FILE << endl;
}

// ========================
// Prediction Models
// ========================
vector<AppScore> predictNextApps(int dayType, int hour, const string& prevApp, double threshold) {
    vector<AppScore> results;
    double alpha = 0.4; // weight for Time-based frequency
    double beta = 0.6;  // weight for Markov chain

    // Total counts for normalization
    int totalTimeCount = 0;
    int totalMarkovCount = 0;

    for (size_t i = 0; i < usageDB.size(); i++) {
        if (usageDB[i].dayType == dayType && usageDB[i].hour == hour) {
            totalTimeCount++;
        }
        if (usageDB[i].prevApp == prevApp) {
            totalMarkovCount++;
        }
    }

    for (size_t a = 0; a < knownApps.size(); a++) {
        string candidate = knownApps[a];
        int timeMatch = 0;
        int markovMatch = 0;

        for (size_t i = 0; i < usageDB.size(); i++) {
            if (usageDB[i].dayType == dayType && usageDB[i].hour == hour && usageDB[i].app == candidate) {
                timeMatch++;
            }
            if (usageDB[i].prevApp == prevApp && usageDB[i].app == candidate) {
                markovMatch++;
            }
        }

        double tScore = (totalTimeCount > 0) ? ((double)timeMatch / totalTimeCount) : 0.0;
        double mScore = (totalMarkovCount > 0) ? ((double)markovMatch / totalMarkovCount) : 0.0;
        double combined = (alpha * tScore) + (beta * mScore);

        if (combined >= threshold) {
            AppScore s;
            s.app = candidate;
            s.timeScore = tScore;
            s.markovScore = mScore;
            s.totalScore = combined;
            results.push_back(s);
        }
    }

    // Simple bubble sort descending by totalScore
    for (size_t i = 0; i < results.size(); i++) {
        for (size_t j = i + 1; j < results.size(); j++) {
            if (results[j].totalScore > results[i].totalScore) {
                AppScore tmp = results[i];
                results[i] = results[j];
                results[j] = tmp;
            }
        }
    }

    return results;
}

// ========================
// Evaluation: Top-1 & Top-3 Accuracy
// ========================
void evaluateAccuracy() {
    if (usageDB.size() < 30) {
        cout << "[Eval] Not enough records to evaluate." << endl;
        return;
    }

    // Evaluate on the last 30 records (test split)
    size_t startIdx = usageDB.size() - 30;
    int top1Hits = 0;
    int top3Hits = 0;
    int totalTests = 0;

    for (size_t i = startIdx; i < usageDB.size(); i++) {
        UsageRecord actual = usageDB[i];

        usageDB.erase(usageDB.begin() + i);

        vector<AppScore> preds = predictNextApps(actual.dayType, actual.hour, actual.prevApp, 0.0);

        usageDB.insert(usageDB.begin() + i, actual);

        if (preds.empty()) continue;

        totalTests++;
        if (preds[0].app == actual.app) {
            top1Hits++;
        }
        for (size_t k = 0; k < preds.size() && k < 3; k++) {
            if (preds[k].app == actual.app) {
                top3Hits++;
                break;
            }
        }
    }

    double top1Acc = (totalTests > 0) ? (100.0 * top1Hits / totalTests) : 0.0;
    double top3Acc = (totalTests > 0) ? (100.0 * top3Hits / totalTests) : 0.0;

    cout << "\n--- Evaluation Results (Last " << totalTests << " transitions) ---" << endl;
    cout << "Top-1 Accuracy: " << top1Acc << "% (" << top1Hits << "/" << totalTests << ")" << endl;
    cout << "Top-3 Accuracy: " << top3Acc << "% (" << top3Hits << "/" << totalTests << ")" << endl;
    cout << "------------------------------------------\n" << endl;

    // Log evaluation accuracy results to file
    ofstream accFile("accuracy_results.txt", ios::app);
    if (accFile.is_open()) {
        accFile << "Tests: " << totalTests
                << " | Top-1 Accuracy: " << top1Acc << "% (" << top1Hits << "/" << totalTests << ")"
                << " | Top-3 Accuracy: " << top3Acc << "% (" << top3Hits << "/" << totalTests << ")" << endl;
        accFile.close();
    }
}

// ========================
// Tracker Thread Function
// ========================
void* trackerThreadFunc(void* arg) {
    (void)arg;

    long tick = 2000;

    cout << "[Tracker Thread] Started (polling every 2 seconds)..." << endl;
    int step = 0;
    while (!stopFlag) {
        sleep(2);
        time_t now = time(0);
        tm* ltm = localtime(&now);
        int currentHour = ltm->tm_hour;
        int currentDayType = (ltm->tm_wday == 0 || ltm->tm_wday == 6) ? 1 : 0;

        // Try real X11 active window detection first
        bool isSimulated = false;
        string detected = getActiveAppX11();
        if (detected.empty()) {
            // Fallback simulation if xdotool is not installed in VM
            string simOrder[] = {"code", "browser", "editor", "terminal", "code"};
            detected = simOrder[step % 5];
            step++;
            isSimulated = true;
        }

        pthread_mutex_lock(&dbMutex);

        if (detected != currentApp) {
            previousApp = currentApp;
            currentApp = detected;

            registerApp(currentApp);
            if (!isSimulated) {
                UsageRecord rec;
                rec.app = currentApp;
                rec.dayType = currentDayType;
                rec.hour = currentHour;
                rec.timestamp = tick++;
                rec.prevApp = previousApp;

                usageDB.push_back(rec);
                saveRecordToFile(rec);
            }

            cout << "\n[Tracker] Switch detected: " << previousApp
                 << " -> " << currentApp << endl;

            // Show Top-3 predictions for the NEXT app
            vector<AppScore> preds = predictNextApps(currentDayType, currentHour, currentApp, 0.15);
            cout << "[Predictor] Top next-app predictions (threshold >= 0.15):" << endl;
            for (size_t i = 0; i < preds.size() && i < 3; i++) {
                cout << "  " << (i + 1) << ". " << preds[i].app
                     << " (Total: " << preds[i].totalScore
                     << ", Time: " << preds[i].timeScore
                     << ", Markov: " << preds[i].markovScore << ")" << endl;
            }
        }

        pthread_mutex_unlock(&dbMutex);
    }

    cout << "[Tracker Thread] Finished." << endl;
    return NULL;
}

// ========================
// Exposed API & Main
// ========================
// Preloader and Dashboard can fetch next-app predictions using this function
vector<AppScore> getCurrentPredictions() {
    time_t now = time(0);
    tm* ltm = localtime(&now);
    int currentHour = ltm->tm_hour;
    int currentDayType = (ltm->tm_wday == 0 || ltm->tm_wday == 6) ? 1 : 0;
    return predictNextApps(currentDayType, currentHour, currentApp, 0.0);
}

#ifdef STANDALONE_TEST
int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    struct sigaction sa;
    sa.sa_handler = handleSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    srand(42); // fixed seed for repeatable demo results

    cout << "=== Predictive OS: App Tracker & Usage Predictor ===" << endl;
    cout << "Student: Tehreem Shafique (2024-cs-047)" << endl;

   // Step 1: Generate synthetic history if --generate flag is passed or file is empty
    if (argc > 1 && string(argv[1]) == "--generate") {
        generateSyntheticHistory();
    } else {
        loadHistoryFromFile();
        if (usageDB.empty()) {
            generateSyntheticHistory();
        }
    }

    // Step 2: Evaluate Top-1 and Top-3 prediction accuracy and log to file
    evaluateAccuracy();

    // Step 3: Start the App Tracker thread (polls every 2 seconds)
    pthread_t trackerTid;
    if (pthread_create(&trackerTid, NULL, trackerThreadFunc, NULL) != 0) {
        perror("pthread_create");
        return 1;
    }

    pthread_join(trackerTid, NULL);

    cout << "\nDone! Usage history saved to '" << DB_FILE << "'." << endl;
    return 0;
}
#endif
