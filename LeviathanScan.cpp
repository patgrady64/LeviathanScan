#include <iostream>
#include <fstream>
#include <filesystem>
#include <queue>
#include <vector>
#include <string>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <thread>
#include <mutex>
#include <atomic>
#include <map>
#include <Windows.h>
#include <shellapi.h>

namespace fs = std::filesystem;
using namespace std::chrono;

// Structure to hold our "Heavy Hitters"
struct FileMetadata {
    std::string name;
    std::string path;
    uintmax_t size;
    bool operator>(const FileMetadata& other) const { return size > other.size; }
};

class LeviathanScanner {
private:
    fs::path root;
    std::priority_queue<FileMetadata, std::vector<FileMetadata>, std::greater<FileMetadata>> globalTopFiles;
    std::map<std::string, uintmax_t> folderTotals;
    std::mutex dataMutex;

    std::atomic<size_t> totalScanned{ 0 };   // For the live speedometer
    std::atomic<size_t> bigFilesFound{ 0 };  // For the actual count of 100MB+ files
    steady_clock::time_point startTime;

    // Filter Constant: 100MB (adjust as needed)
    const uintmax_t MIN_SIZE = 100ULL * 1024 * 1024;

    std::string formatSize(uintmax_t bytes) {
        const char* suffixes[] = { "B", "KB", "MB", "GB", "TB" };
        int i = 0;
        double dblBytes = static_cast<double>(bytes);
        while (dblBytes > 1024 && i < 4) { dblBytes /= 1024; i++; }
        std::stringstream ss;
        ss << std::fixed << std::setprecision(2) << dblBytes << " " << suffixes[i];
        return ss.str();
    }

    void scanDirectory(fs::path path, bool isMainRoot) {
        uintmax_t threadFolderTotal = 0;
        try {
            auto options = fs::directory_options::skip_permission_denied;
            std::error_code ec;

            for (auto it = fs::recursive_directory_iterator(path, options, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) { ec.clear(); continue; }

                totalScanned++; // Increment for every file to show speed
                const auto& entry = *it;

                // Optimization: Root scan skips Users/Windows to avoid double-work and system lag
                if (isMainRoot && fs::is_directory(entry, ec)) {
                    std::string folderName = entry.path().filename().string();
                    if (folderName == "Users" || folderName == "Windows") {
                        it.disable_recursion_pending();
                        continue;
                    }
                }

                if (fs::is_directory(entry, ec)) continue;
                if (fs::is_symlink(entry, ec) || fs::is_character_file(entry, ec)) continue;

                uintmax_t fSize = fs::file_size(entry, ec);

                // 100MB TURBO FILTER
                if (ec || fSize < MIN_SIZE || fSize >(20ULL * 1024 * 1024 * 1024 * 1024)) continue;

                bigFilesFound++;
                threadFolderTotal += fSize;

                FileMetadata data;
                data.name = entry.path().filename().string();
                data.path = entry.path().string();
                data.size = fSize;

                std::lock_guard<std::mutex> lock(dataMutex);
                globalTopFiles.push(data);
                if (globalTopFiles.size() > 100) globalTopFiles.pop();
            }

            std::lock_guard<std::mutex> lock(dataMutex);
            folderTotals[path.string()] += threadFolderTotal;
        }
        catch (...) {}
    }

public:
    LeviathanScanner(std::string path) : root(path) {}

    void run() {
        std::cout << "--- LeviathanScan: Mach 1 (100MB+ Only) ---\n";
        startTime = steady_clock::now();
        std::vector<std::thread> threads;
        std::error_code ec;

        // 1. Launch Harpoons into specific User folders
        char* buf = nullptr; size_t sz = 0;
        if (_dupenv_s(&buf, &sz, "USERPROFILE") == 0 && buf != nullptr) {
            std::string up(buf);
            std::vector<std::string> subs = { "\\Downloads", "\\Videos", "\\Desktop", "\\OneDrive\\Downloads", "\\Documents" };
            for (const auto& s : subs) {
                fs::path p(up + s);
                if (fs::exists(p, ec)) {
                    std::cout << "[Heartbeat] Harpooning: " << s << "\n";
                    threads.emplace_back(&LeviathanScanner::scanDirectory, this, p, false);
                }
            }
            free(buf);
        }

        // 2. Launch Background Root Scan (Program Files, etc.)
        threads.emplace_back(&LeviathanScanner::scanDirectory, this, root, true);

        // 3. REPORTER: Live Feedback
        std::atomic<bool> keepReporting{ true };
        std::thread reporter([&]() {
            while (keepReporting) {
                auto now = steady_clock::now();
                auto elapsed = duration_cast<milliseconds>(now - startTime).count();
                if (elapsed > 0) {
                    size_t scanned = totalScanned.load();
                    size_t bigFound = bigFilesFound.load();
                    double sec = elapsed / 1000.0;

                    // Format: [Time] Files Scanned | Found 100MB+ | Speed
                    std::cout << "\r" << std::string(115, ' ') << "\r";
                    std::cout << "[" << std::fixed << std::setprecision(1) << sec << "s] "
                        << "Scanned: " << scanned << " | Found: " << bigFound
                        << " | Speed: " << (int)(scanned / sec) << " f/s" << std::flush;
                }
                std::this_thread::sleep_for(milliseconds(200));
            }
            });

        // Wait for all threads to finish
        for (auto& t : threads) if (t.joinable()) t.join();
        keepReporting = false;
        if (reporter.joinable()) reporter.join();

        exportResults();
    }

    void exportResults() {
        std::string fileName = "LeviathanResults.txt";
        std::ofstream outFile(fileName);
        std::vector<FileMetadata> res;

        while (!globalTopFiles.empty()) {
            res.push_back(globalTopFiles.top());
            globalTopFiles.pop();
        }

        std::cout << "\n\n--- FINAL RESULTS (Top 100 Files > 100MB) ---\n";
        for (auto it = res.rbegin(); it != res.rend(); ++it) {
            std::string entry = it->name + " (" + formatSize(it->size) + ")\n Path: " + it->path + "\n";

            // Console highlight for Downloads
            if (it->path.find("Downloads") != std::string::npos) {
                std::cout << ">> [DOWNLOADS]: " << it->name << " (" << formatSize(it->size) << ")\n";
            }
            outFile << entry << "-----------\n";
        }

        outFile << "\n--- HARPOON TOTALS ---\n";
        for (auto const& [path, size] : folderTotals) {
            outFile << path << ": " << formatSize(size) << "\n";
        }

        outFile.close();
        MessageBeep(MB_ICONASTERISK);
        std::cout << "\nAnalysis Complete. Results opened in Notepad.\n";
        ShellExecuteA(NULL, "open", fileName.c_str(), NULL, NULL, SW_SHOWNORMAL);
    }
};

int main() {
    try {
        LeviathanScanner scanner("C:\\");
        scanner.run();
    }
    catch (const std::exception& e) {
        std::cerr << "CRITICAL ERROR: " << e.what() << std::endl;
    }

    std::cout << "Press Enter to close.";
    std::cin.get();
    return 0;
}