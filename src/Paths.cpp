#include "Paths.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace {
    fs::path executablePath;
    fs::path resourcesDirectory;
    fs::path saveDirectory;

    fs::path findExecutable() {
#ifdef _WIN32
        std::vector<wchar_t> buffer(32768);
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length > 0 && length < buffer.size()) return fs::path(std::wstring(buffer.data(), length));
#elif defined(__APPLE__)
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::vector<char> buffer(size + 1);
        if (_NSGetExecutablePath(buffer.data(), &size) == 0) {
            std::error_code error;
            const fs::path resolved = fs::canonical(buffer.data(), error);
            return error ? fs::path(buffer.data()) : resolved;
        }
#else
        std::error_code error;
        const fs::path resolved = fs::read_symlink("/proc/self/exe", error);
        if (!error) return resolved;
#endif
        return fs::current_path() / "CraftMine";
    }

    fs::path userDataDirectory() {
#ifdef _WIN32
        if (const char* appData = std::getenv("APPDATA")) return fs::path(appData) / "CraftMine";
#elif defined(__APPLE__)
        if (const char* home = std::getenv("HOME")) return fs::path(home) / "Library" / "Application Support" / "CraftMine";
#else
        if (const char* data = std::getenv("XDG_DATA_HOME"); data != nullptr && data[0] != '\0') return fs::path(data) / "CraftMine";
        if (const char* home = std::getenv("HOME")) return fs::path(home) / ".local" / "share" / "CraftMine";
#endif
        return executablePath.parent_path() / "save";
    }
}

void Paths::initialise() {
    executablePath = findExecutable();
    const fs::path folder = executablePath.parent_path();
    std::error_code error;
    fs::current_path(folder, error); // shaders/ and the like are found from here
    resourcesDirectory = fs::exists(folder / "resources", error) ? folder / "resources" : folder / ".." / "resources";
#ifdef CRAFTMINE_RELEASE
    saveDirectory = userDataDirectory();
#else
    saveDirectory = folder / ".." / "save";
#endif
    fs::create_directories(saveDirectory, error);
    std::cout << "[Paths] Resources: " << resourcesDirectory.string() << ", saves: " << saveDirectory.string() << std::endl;
}

std::string Paths::executable() {
    return executablePath.string();
}

std::string Paths::executableDirectory() {
    return executablePath.parent_path().string();
}

std::string Paths::resource(const std::string& relative) {
    return (resourcesDirectory / relative).string();
}

std::string Paths::saveFolder() {
    return saveDirectory.string();
}

std::string Paths::save(const std::string& relative) {
    const fs::path path = saveDirectory / relative;
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    return path.string();
}
