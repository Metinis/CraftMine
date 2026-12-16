#include "Updater.h"

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <system_error>
#include <thread>
#include <vector>

#include "Graphics/Json.h"
#include "Paths.h"
#include "Version.h"

#ifdef _WIN32
#include <windows.h>
#define popen _popen
#define pclose _pclose
#else
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace {
#if defined(_WIN32)
    constexpr const char* ASSET = "CraftMine-windows.zip";
#elif defined(__APPLE__)
    constexpr const char* ASSET = "CraftMine-macos.zip";
#else
    constexpr const char* ASSET = "CraftMine-linux.tar.gz";
#endif

    std::string quote(const std::string& text) {
        return "\"" + text + "\"";
    }

    // Runs a shell command; its output in `output`. True if it succeeded.
    bool run(std::string command, std::string* output = nullptr) {
#ifdef _WIN32
        command = "\"" + command + "\""; // cmd /c drops the outer quotes
#endif
        command += " 2>&1";
        FILE* pipe = popen(command.c_str(), "r");
        if (pipe == nullptr) return false;
        char buffer[4096];
        std::string text;
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr) text += buffer;
        const int status = pclose(pipe);
        if (output != nullptr) *output = text;
#ifdef _WIN32
        return status == 0;
#else
        return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
    }

    fs::path stagingFolder() {
        std::error_code error;
        return fs::temp_directory_path(error) / "CraftMineUpdate";
    }

#ifdef __APPLE__
    // CraftMine.app around Contents/MacOS/CraftMine, or nothing if the game doesn't run from an app.
    fs::path appBundle() {
        const fs::path bundle = fs::path(Paths::executableDirectory()).parent_path().parent_path();
        return bundle.extension() == ".app" ? bundle : fs::path();
    }
#endif

    // Windows and Linux: the files of the package replace those next to the executable. Files in use
    // can't be overwritten but can be renamed, so the old ones become *.old (removed on the next start).
    bool replaceFiles(const fs::path& from, const fs::path& to, std::string& error) {
        std::vector<fs::path> renamed;
        std::error_code ec;
        auto undo = [&] {
            for (const fs::path& file : renamed) {
                std::error_code ignored;
                fs::remove(file, ignored);
                fs::rename(file.string() + ".old", file, ignored);
            }
        };
        for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const fs::path target = to / fs::relative(it->path(), from);
            if (it->is_directory()) {
                fs::create_directories(target, ec);
                if (ec) break;
                continue;
            }
            if (fs::exists(target)) {
                const fs::path old = target.string() + ".old";
                fs::remove(old, ec);
                fs::rename(target, old, ec);
                if (ec) break;
                renamed.push_back(target);
            }
            fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, ec);
            if (ec) break;
        }
        if (ec) {
            error = "Could not replace the game's files: " + ec.message();
            undo();
            return false;
        }
        return true;
    }
}

Updater& Updater::instance() {
    static Updater updater;
    return updater;
}

std::string Updater::latestVersion() const {
    std::lock_guard<std::mutex> lock(status->mutex);
    return status->latest;
}

std::string Updater::error() const {
    std::lock_guard<std::mutex> lock(status->mutex);
    return status->error;
}

bool Updater::isNewer(const std::string& a, const std::string& b) {
    const auto numbers = [](const std::string& tag) {
        std::vector<long> out;
        long value = -1;
        for (const char c : tag) {
            if (c >= '0' && c <= '9') value = (value < 0 ? 0 : value * 10) + (c - '0');
            else if (value >= 0) { out.push_back(value); value = -1; }
        }
        if (value >= 0) out.push_back(value);
        return out;
    };
    return numbers(a) > numbers(b);
}

void Updater::start() {
#ifdef CRAFTMINE_RELEASE
    if (std::string(Version::CURRENT) == "dev") return;
    // Left behind by the last update.
    std::error_code error;
#ifdef __APPLE__
    if (const fs::path bundle = appBundle(); !bundle.empty()) fs::remove_all(bundle.string() + ".old", error);
#else
    std::vector<fs::path> old;
    for (auto it = fs::recursive_directory_iterator(Paths::executableDirectory(), error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (it->path().extension() == ".old") old.push_back(it->path());
    }
    for (const fs::path& file : old) fs::remove(file, error);
#endif
    fs::remove_all(stagingFolder(), error);
    status->state = State::Checking;
    std::thread(check, status).detach();
#endif
}

void Updater::check(std::shared_ptr<Status> status) {
    std::string response;
    const std::string url = std::string("https://api.github.com/repos/") + repository() + "/releases/latest";
    if (!run("curl -fsSL --max-time 8 -H " + quote("Accept: application/vnd.github+json") + " " + quote(url), &response)) {
        std::cout << "[Update] Could not check for updates" << std::endl; // offline: nothing to say
        status->state = State::UpToDate;
        return;
    }
    const Json release = Json::parse(response);
    const std::string tag = release["tag_name"].string();
    std::string assetUrl;
    long long size = 0;
    for (const Json& asset : release["assets"].items()) {
        if (asset["name"].string() == ASSET) {
            assetUrl = asset["browser_download_url"].string();
            size = static_cast<long long>(asset["size"].number());
        }
    }
    // Only files of this repository's releases.
    const std::string expected = std::string("https://github.com/") + repository() + "/releases/download/";
    if (tag.empty() || assetUrl.rfind(expected, 0) != 0 || !isNewer(tag, Version::CURRENT)) {
        std::cout << "[Update] " << (tag.empty() ? "No release found" : "Latest release: " + tag) << ", running " << Version::CURRENT << std::endl;
        status->state = State::UpToDate;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(status->mutex);
        status->latest = tag;
        status->assetUrl = assetUrl;
        status->assetSize = size;
    }
    std::cout << "[Update] " << tag << " is available (running " << Version::CURRENT << ")" << std::endl;
    status->state = State::Available;
}

void Updater::install() {
    if (status->state != State::Available) return;
    status->state = State::Downloading;
    std::thread(download, status).detach();
}

void Updater::download(std::shared_ptr<Status> status) {
    auto fail = [&status](const std::string& message) {
        std::cerr << "[Update] " << message << std::endl;
        std::lock_guard<std::mutex> lock(status->mutex);
        status->error = message;
        status->state = State::Failed;
    };
    std::string url;
    long long size = 0;
    {
        std::lock_guard<std::mutex> lock(status->mutex);
        url = status->assetUrl;
        size = status->assetSize;
    }
    const fs::path staging = stagingFolder();
    std::error_code ec;
    fs::remove_all(staging, ec);
    fs::create_directories(staging / "files", ec);
    const fs::path archive = staging / ASSET;
    std::string output;
    if (!run("curl -fsSL --max-time 600 -o " + quote(archive.string()) + " " + quote(url), &output)) {
        fail("The download failed. Check your internet connection");
        return;
    }
    if (size > 0 && static_cast<long long>(fs::file_size(archive, ec)) != size) {
        fail("The download is incomplete");
        return;
    }
    const fs::path files = staging / "files";
#if defined(__APPLE__)
    const bool unpacked = run("ditto -x -k " + quote(archive.string()) + " " + quote(files.string()), &output);
#else
    const bool unpacked = run("tar -xf " + quote(archive.string()) + " -C " + quote(files.string()), &output);
#endif
    if (!unpacked) {
        fail("Could not unpack the update: " + output);
        return;
    }

#ifdef __APPLE__
    const fs::path bundle = appBundle();
    const fs::path fresh = files / "CraftMine.app";
    if (bundle.empty() || !fs::exists(fresh)) {
        fail(bundle.empty() ? "Not running from CraftMine.app: download the new version yourself" : "The update has no CraftMine.app");
        return;
    }
    // The running app can be moved aside; the new one takes its place.
    const fs::path old = bundle.string() + ".old";
    fs::remove_all(old, ec);
    fs::rename(bundle, old, ec);
    if (ec) {
        fail("Could not move the old version aside: " + ec.message());
        return;
    }
    if (!run("ditto " + quote(fresh.string()) + " " + quote(bundle.string()), &output)) {
        fs::remove_all(bundle, ec);
        fs::rename(old, bundle, ec);
        fail("Could not install the update: " + output);
        return;
    }
    run("xattr -dr com.apple.quarantine " + quote(bundle.string()));
#else
    // The package has one folder (CraftMine/) with everything next to the executable.
    fs::path root = files;
    for (const auto& entry : fs::directory_iterator(files, ec)) {
        if (entry.is_directory()) root = entry.path();
    }
    std::string error;
    if (!replaceFiles(root, Paths::executableDirectory(), error)) {
        fail(error);
        return;
    }
#endif
    fs::remove_all(staging, ec);
    std::cout << "[Update] Installed" << std::endl;
    status->state = State::Installed;
}

bool Updater::launchNewVersion() {
    if (status->state != State::Installed) return false;
#if defined(_WIN32)
    const std::wstring exe = fs::path(Paths::executable()).wstring();
    const std::wstring folder = fs::path(Paths::executableDirectory()).wstring();
    std::wstring commandLine = L"\"" + exe + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &startup, &process)) return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
#elif defined(__APPLE__)
    return run("open -n " + quote(appBundle().string()));
#else
    const std::string exe = Paths::executable();
    char* argv[] = {const_cast<char*>(exe.c_str()), nullptr};
    pid_t pid = 0;
    return posix_spawn(&pid, exe.c_str(), nullptr, nullptr, argv, environ) == 0;
#endif
}
