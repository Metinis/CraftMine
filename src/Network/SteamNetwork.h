#ifndef CRAFTMINE_STEAMNETWORK_H
#define CRAFTMINE_STEAMNETWORK_H
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Connection.h"

// Playing with Steam friends, without addresses or open ports: the host opens a Steam lobby that
// friends find or are invited to, and the packets go through Steam's network.
// Everything runs on the main thread. Built without Steam (CRAFTMINE_STEAM=OFF) it is never available.
class SteamNetwork {
public:
    SteamNetwork();
    ~SteamNetwork();

    bool available() const;
    // Why it isn't available.
    const std::string& error() const { return errorText; }
    // Steam name, reduced to what names and the font allow.
    std::string playerName() const;

    // Once per frame.
    void update();

    // --- Host ---
    enum class Hosting { Off, Starting, Open, Failed };
    void startHosting(bool friendsCanJoin); // otherwise only with an invite
    void stopHosting();
    Hosting hosting() const;
    // The guests; only valid until stopHosting().
    std::unique_ptr<Listener> createListener();

    struct Friend {
        uint64_t id;
        std::string name;
        bool invited;
    };
    std::vector<Friend> onlineFriends() const;
    void invite(uint64_t friendId);

    // --- Guest ---
    struct Game {
        uint64_t lobby;
        std::string host;
        int players;
        int maxPlayers;
        bool sameVersion;
        bool invited;
    };
    // Games of friends and invites, as far as Steam has answered.
    std::vector<Game> games();
    std::unique_ptr<Connection> join(uint64_t lobby);
    // Set once after the player accepted an invite in Steam.
    std::optional<uint64_t> consumeJoinRequest();

    struct Impl;

private:
    std::unique_ptr<Impl> impl;
    std::string errorText;
};

#endif //CRAFTMINE_STEAMNETWORK_H
