#pragma once
// Updates release builds from the GitHub releases of the repository: a check when the game starts,
// and on request a download that replaces the game's files and starts the new version.
// Uses the curl and tar (or ditto) that come with Windows 10+, macOS and Linux.
#include <atomic>
#include <memory>
#include <mutex>
#include <string>

class Updater {
public:
    enum class State { Disabled, Checking, UpToDate, Available, Downloading, Installed, Failed };

    static Updater& instance();

    // Removes what the last update left behind, then checks for a newer release in the background.
    // Does nothing in local ("dev") builds.
    void start();
    // Downloads and installs the newer release in the background (state Available).
    void install();
    // After a successful install: starts the new version. The caller quits right after.
    bool launchNewVersion();

    State state() const { return status->state.load(); }
    std::string latestVersion() const;
    std::string error() const;

    static const char* repository() { return "Metinis/CraftMine"; }
    // a > b for tags like v1.10.2 (numbers compared, anything else ignored).
    static bool isNewer(const std::string& a, const std::string& b);

private:
    struct Status {
        std::atomic<State> state{State::Disabled};
        std::mutex mutex;
        std::string latest;
        std::string assetUrl;
        long long assetSize = 0;
        std::string error;
    };
    // Shared with the background threads, which may outlive a quitting game.
    std::shared_ptr<Status> status = std::make_shared<Status>();

    static void check(std::shared_ptr<Status> status);
    static void download(std::shared_ptr<Status> status);
};
