#pragma once
// Where the game's files are, wherever it was started from.
#include <string>

namespace Paths {
    // First thing in main: finds the executable and makes its folder the working directory.
    void initialise();

    std::string executable();          // full path of the running executable
    std::string executableDirectory();
    // A file of the game: resources/<relative> next to the executable (packages) or one folder up
    // (the build folder, and CraftMine.app/Contents on macOS).
    std::string resource(const std::string& relative);
    // A file of the save, its folders created. Release builds keep saves in the user's data folder,
    // which updates never touch; local builds in ../save as always.
    std::string save(const std::string& relative);
    // The folder of the save.
    std::string saveFolder();
}
