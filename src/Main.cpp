#include "Paths.h"
#include "Game.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

// Usage: CraftMine [options]
//   --name=<player name>
//   --server=<IP[:port]>   join a server at once instead of opening the menu
//   --singleplayer         start the own world at once
//   --host                 the same, open to the local network
//   --time=<day|night|...|0-24000>, --freeze-time
//   +connect_lobby <id>    passed by Steam after accepting an invite
// The name and the server may also be given without their option, in this order.
int main(int argc, char* argv[])
{
    Paths::initialise(); // before anything opens a file
    Game::LaunchOptions options;
    std::vector<std::string> names;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto value = [&](const std::string& option) -> std::optional<std::string> {
            if (arg.rfind(option, 0) != 0) return std::nullopt;
            return arg.substr(option.size());
        };
        if (const auto time = value("--time=")) {
            options.startTime = DayCycle::parseTime(*time);
            if (!options.startTime) {
                std::cerr << "Invalid " << arg << ": use day, noon, sunset, night, midnight, sunrise or 0-24000" << std::endl;
                return 1;
            }
        } else if (arg == "--freeze-time") {
            options.freezeTime = true;
        } else if (arg == "--singleplayer") {
            options.singleplayer = true;
        } else if (arg == "--host") {
            options.host = true;
        } else if (const auto name = value("--name=")) {
            options.playerName = *name;
        } else if (const auto server = value("--server=")) {
            options.server = *server;
        } else if (arg == "+connect_lobby" && i + 1 < argc) {
            options.steamLobby = std::strtoull(argv[++i], nullptr, 10);
        } else if (arg[0] == '-') {
            std::cerr << "Unknown option " << arg << std::endl;
            return 1;
        } else {
            names.push_back(arg);
        }
    }
    if (!names.empty()) options.playerName = names[0];
    if (names.size() > 1) options.server = names[1];
    // These debug options are about the world, not the menu.
    const bool needsWorld = std::getenv("CRAFTMINE_BENCH") != nullptr || std::getenv("CRAFTMINE_SCREENSHOT") != nullptr;
    if (needsWorld && options.server.empty() && !options.host) options.singleplayer = true;

    Game game(options);
    game.run();

    return 0;
}
