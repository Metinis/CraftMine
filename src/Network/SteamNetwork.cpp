#include "SteamNetwork.h"

#ifdef CRAFTMINE_STEAM

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <utility>

#include <GLFW/glfw3.h>
#include <steam/steam_api.h>

#include "HostServer.h"

namespace {
    // Lobby data. The test app ID is shared with other developers, so lobbies are marked as ours.
    constexpr const char* VERSION_KEY = "craftmine";
    constexpr const char* VERSION = "1"; // change when the packets change
    constexpr const char* HOST_KEY = "host";

    constexpr int SEND_BUFFER = 8 * 1024 * 1024; // the default is too small for a burst of chunks
    constexpr int SEND_RATE = 4 * 1024 * 1024;   // bytes per second
    constexpr double ADMISSION_TIMEOUT = 10.0;

    std::string printable(const char* text) {
        std::string result;
        for (const char* c = text; c != nullptr && *c != '\0'; ++c) {
            if (*c >= 32 && *c < 127) result += *c;
        }
        const size_t first = result.find_first_not_of(' ');
        if (first == std::string::npos) return "";
        result = result.substr(first, result.find_last_not_of(' ') - first + 1);
        return result;
    }

    std::vector<SteamNetworkingConfigValue_t> connectionOptions() {
        std::vector<SteamNetworkingConfigValue_t> options(4);
        options[0].SetInt32(k_ESteamNetworkingConfig_SendBufferSize, SEND_BUFFER);
        options[1].SetInt32(k_ESteamNetworkingConfig_SendRateMax, SEND_RATE);
        options[2].SetInt32(k_ESteamNetworkingConfig_RecvBufferSize, SEND_BUFFER);
        options[3].SetInt32(k_ESteamNetworkingConfig_RecvBufferMessages, 16384);
        return options;
    }

    // A connection whose lobby may still be joined: then there is no handle yet.
    struct Link {
        HSteamNetConnection handle = k_HSteamNetConnection_Invalid;
        CSteamID lobby; // to leave afterwards; guests only
        bool closed = false;
        std::string reason;
    };

    class SteamConnection : public Connection {
    public:
        explicit SteamConnection(std::shared_ptr<Link> link) : link(std::move(link)) {}
        ~SteamConnection() override { SteamConnection::disconnect(); }

        State state() override {
            if (link->closed) return State::Closed;
            if (link->handle == k_HSteamNetConnection_Invalid) return State::Connecting;
            SteamNetConnectionInfo_t info;
            if (!SteamNetworkingSockets()->GetConnectionInfo(link->handle, &info)) return close("Connection lost");
            switch (info.m_eState) {
                case k_ESteamNetworkingConnectionState_Connecting:
                case k_ESteamNetworkingConnectionState_FindingRoute:
                    return State::Connecting;
                case k_ESteamNetworkingConnectionState_Connected:
                    return State::Connected;
                default:
                    std::cout << "[Steam] Connection closed: " << info.m_szEndDebug << std::endl;
                    return close(info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer
                        ? "The host closed the connection" : "Connection lost");
            }
        }

        std::string closeReason() override { return link->reason; }

        void disconnect() override { close(""); }

        void sendPacket(const uint8_t type, const std::vector<uint8_t>& payload) override {
            if (link->closed || link->handle == k_HSteamNetConnection_Invalid) return;
            std::vector<uint8_t> message;
            message.reserve(1 + payload.size());
            message.push_back(type);
            message.insert(message.end(), payload.begin(), payload.end());
            const EResult result = SteamNetworkingSockets()->SendMessageToConnection(
                link->handle, message.data(), static_cast<uint32>(message.size()), k_nSteamNetworkingSend_Reliable, nullptr);
            // A lost packet would leave the worlds different, so there is no way to go on.
            if (result == k_EResultLimitExceeded) close("The connection is too slow");
        }

        std::vector<Packet> processIncoming() override {
            std::vector<Packet> packets;
            if (link->closed || link->handle == k_HSteamNetConnection_Invalid) return packets;
            SteamNetworkingMessage_t* messages[64];
            int count;
            do {
                count = SteamNetworkingSockets()->ReceiveMessagesOnConnection(link->handle, messages, 64);
                for (int i = 0; i < count; ++i) {
                    const auto* data = static_cast<const uint8_t*>(messages[i]->GetData());
                    const size_t size = messages[i]->GetSize();
                    if (size > 0) packets.push_back({data[0], std::vector<uint8_t>(data + 1, data + size)});
                    messages[i]->Release();
                }
            } while (count == 64);
            return packets;
        }

        size_t pendingBytes() override {
            SteamNetConnectionRealTimeStatus_t status{};
            if (link->closed || link->handle == k_HSteamNetConnection_Invalid ||
                SteamNetworkingSockets()->GetConnectionRealTimeStatus(link->handle, &status, 0, nullptr) != k_EResultOK) return 0;
            return static_cast<size_t>(std::max(status.m_cbPendingReliable, 0));
        }

    private:
        std::shared_ptr<Link> link;

        State close(const std::string& reason) {
            if (link->closed) return State::Closed;
            link->closed = true;
            link->reason = reason;
            if (link->handle != k_HSteamNetConnection_Invalid) {
                // Linger: deliver what was already sent, like the reason of a rejection.
                SteamNetworkingSockets()->CloseConnection(link->handle, k_ESteamNetConnectionEnd_App_Generic, nullptr, true);
            }
            if (link->lobby.IsValid()) SteamMatchmaking()->LeaveLobby(link->lobby);
            return State::Closed;
        }
    };
}

struct SteamNetwork::Impl {
    // Host
    Hosting hosting = Hosting::Off;
    CSteamID lobby;
    HSteamListenSocket listenSocket = k_HSteamListenSocket_Invalid;
    struct Candidate {
        HSteamNetConnection handle;
        CSteamID user;
        double time;
    };
    std::vector<Candidate> candidates; // want to connect
    std::shared_ptr<std::vector<std::unique_ptr<Connection>>> guests = std::make_shared<std::vector<std::unique_ptr<Connection>>>();
    std::set<uint64_t> invitedFriends;

    // Guest
    std::shared_ptr<Link> joining;
    std::optional<uint64_t> joinRequest;
    std::map<uint64_t, std::string> invites; // lobby -> name of the friend
    double lastRequest = -1e9;

    void onLobbyCreated(LobbyCreated_t* result, bool failed);
    void onLobbyEntered(LobbyEnter_t* result, bool failed);
    CCallResult<Impl, LobbyCreated_t> lobbyCreated;
    CCallResult<Impl, LobbyEnter_t> lobbyEntered;

    STEAM_CALLBACK(Impl, onConnectionStatus, SteamNetConnectionStatusChangedCallback_t);
    STEAM_CALLBACK(Impl, onJoinRequested, GameLobbyJoinRequested_t);
    STEAM_CALLBACK(Impl, onInvite, LobbyInvite_t);

    void admitGuests();
    bool isMember(CSteamID user) const;
};

SteamNetwork::SteamNetwork() {
    // Read by Steam instead of a steam_appid.txt in the working directory.
    for (const char* name : {"SteamAppId", "SteamGameId"}) {
        if (std::getenv(name) != nullptr) continue;
#ifdef _WIN32
        _putenv_s(name, CRAFTMINE_STEAM_APP_ID);
#else
        setenv(name, CRAFTMINE_STEAM_APP_ID, 0);
#endif
    }
    SteamErrMsg message = {};
    const ESteamAPIInitResult result = SteamAPI_InitEx(&message);
    if (result != k_ESteamAPIInitResult_OK) {
        errorText = !SteamAPI_IsSteamRunning() || result == k_ESteamAPIInitResult_NoSteamClient ? "Steam is not running" : "Steam is not available";
        std::cout << "[Steam] " << errorText << ": " << message << std::endl;
        return;
    }
    impl = std::make_unique<Impl>();
    SteamNetworkingUtils()->InitRelayNetworkAccess();
    std::cout << "[Steam] Connected, app " << SteamUtils()->GetAppID() << std::endl;
}

SteamNetwork::~SteamNetwork() {
    if (!impl) return;
    stopHosting();
    impl.reset();
    SteamAPI_Shutdown();
}

bool SteamNetwork::available() const { return impl != nullptr; }

std::string SteamNetwork::playerName() const {
    return impl ? printable(SteamFriends()->GetPersonaName()).substr(0, 16) : "";
}

void SteamNetwork::update() {
    if (!impl) return;
    SteamAPI_RunCallbacks();
    impl->admitGuests();
}

// ---------------------------------------------------------------------------
// Host
// ---------------------------------------------------------------------------
void SteamNetwork::startHosting(const bool friendsCanJoin) {
    if (!impl || impl->hosting == Hosting::Starting || impl->hosting == Hosting::Open) return;
    impl->hosting = Hosting::Starting;
    impl->lobbyCreated.Set(SteamMatchmaking()->CreateLobby(friendsCanJoin ? k_ELobbyTypeFriendsOnly : k_ELobbyTypePrivate,
                                                           static_cast<int>(HostServer::MAX_PLAYERS)),
                           impl.get(), &Impl::onLobbyCreated);
}

void SteamNetwork::Impl::onLobbyCreated(LobbyCreated_t* result, const bool failed) {
    if (failed || result->m_eResult != k_EResultOK) {
        std::cerr << "[Steam] Could not create a lobby: " << (failed ? -1 : static_cast<int>(result->m_eResult)) << std::endl;
        hosting = Hosting::Failed;
        return;
    }
    lobby = CSteamID(result->m_ulSteamIDLobby);
    const std::vector<SteamNetworkingConfigValue_t> options = connectionOptions();
    listenSocket = SteamNetworkingSockets()->CreateListenSocketP2P(0, static_cast<int>(options.size()), options.data());
    SteamMatchmaking()->SetLobbyData(lobby, HOST_KEY, printable(SteamFriends()->GetPersonaName()).c_str());
    SteamMatchmaking()->SetLobbyData(lobby, VERSION_KEY, VERSION);
    hosting = Hosting::Open;
    std::cout << "[Steam] Lobby " << lobby.ConvertToUint64() << " is open" << std::endl;
}

void SteamNetwork::stopHosting() {
    if (!impl || impl->hosting == Hosting::Off) return;
    impl->lobbyCreated.Cancel();
    impl->guests->clear();
    for (const Impl::Candidate& candidate : impl->candidates) {
        SteamNetworkingSockets()->CloseConnection(candidate.handle, k_ESteamNetConnectionEnd_App_Generic, nullptr, false);
    }
    impl->candidates.clear();
    if (impl->listenSocket != k_HSteamListenSocket_Invalid) SteamNetworkingSockets()->CloseListenSocket(impl->listenSocket);
    impl->listenSocket = k_HSteamListenSocket_Invalid;
    if (impl->lobby.IsValid()) SteamMatchmaking()->LeaveLobby(impl->lobby);
    impl->lobby = CSteamID();
    impl->invitedFriends.clear();
    impl->hosting = Hosting::Off;
}

SteamNetwork::Hosting SteamNetwork::hosting() const { return impl ? impl->hosting : Hosting::Off; }

std::unique_ptr<Listener> SteamNetwork::createListener() {
    struct SteamListener : Listener {
        std::shared_ptr<std::vector<std::unique_ptr<Connection>>> guests;
        std::vector<std::unique_ptr<Connection>> accept() override { return std::exchange(*guests, {}); }
    };
    auto listener = std::make_unique<SteamListener>();
    if (impl) listener->guests = impl->guests;
    else listener->guests = std::make_shared<std::vector<std::unique_ptr<Connection>>>();
    return listener;
}

void SteamNetwork::Impl::onConnectionStatus(SteamNetConnectionStatusChangedCallback_t* status) {
    // Established connections look at their state themselves.
    if (status->m_info.m_hListenSocket == k_HSteamListenSocket_Invalid || status->m_info.m_hListenSocket != listenSocket) return;
    if (status->m_info.m_eState == k_ESteamNetworkingConnectionState_Connecting &&
        status->m_eOldState == k_ESteamNetworkingConnectionState_None) {
        candidates.push_back({status->m_hConn, status->m_info.m_identityRemote.GetSteamID(), glfwGetTime()});
    }
}

bool SteamNetwork::Impl::isMember(const CSteamID user) const {
    const int count = SteamMatchmaking()->GetNumLobbyMembers(lobby);
    for (int i = 0; i < count; ++i) {
        if (SteamMatchmaking()->GetLobbyMemberByIndex(lobby, i) == user) return true;
    }
    return false;
}

// Only members of the lobby may connect. Their connection can arrive before the news of their joining.
void SteamNetwork::Impl::admitGuests() {
    for (size_t i = 0; i < candidates.size();) {
        const Candidate candidate = candidates[i];
        const bool member = isMember(candidate.user);
        if (!member && glfwGetTime() - candidate.time < ADMISSION_TIMEOUT) {
            ++i;
            continue;
        }
        candidates.erase(candidates.begin() + static_cast<std::ptrdiff_t>(i));
        if (member && SteamNetworkingSockets()->AcceptConnection(candidate.handle) == k_EResultOK) {
            auto link = std::make_shared<Link>();
            link->handle = candidate.handle;
            guests->push_back(std::make_unique<SteamConnection>(std::move(link)));
        } else {
            SteamNetworkingSockets()->CloseConnection(candidate.handle, k_ESteamNetConnectionEnd_App_Generic, "Not in the lobby", false);
        }
    }
}

std::vector<SteamNetwork::Friend> SteamNetwork::onlineFriends() const {
    std::vector<Friend> friends;
    if (!impl) return friends;
    const int count = SteamFriends()->GetFriendCount(k_EFriendFlagImmediate);
    for (int i = 0; i < count; ++i) {
        const CSteamID id = SteamFriends()->GetFriendByIndex(i, k_EFriendFlagImmediate);
        if (SteamFriends()->GetFriendPersonaState(id) == k_EPersonaStateOffline) continue;
        if (impl->lobby.IsValid() && impl->isMember(id)) continue;
        std::string name = printable(SteamFriends()->GetFriendPersonaName(id));
        if (name.empty()) name = "(friend " + std::to_string(id.GetAccountID()) + ")"; // not in the font
        friends.push_back({id.ConvertToUint64(), name, impl->invitedFriends.count(id.ConvertToUint64()) != 0});
    }
    std::sort(friends.begin(), friends.end(), [](const Friend& a, const Friend& b) { return a.name < b.name; });
    return friends;
}

void SteamNetwork::invite(const uint64_t friendId) {
    if (!impl || impl->hosting != Hosting::Open) return;
    if (SteamMatchmaking()->InviteUserToLobby(impl->lobby, CSteamID(static_cast<uint64>(friendId)))) impl->invitedFriends.insert(friendId);
}

// ---------------------------------------------------------------------------
// Guest
// ---------------------------------------------------------------------------
void SteamNetwork::Impl::onInvite(LobbyInvite_t* invite) {
    if (CGameID(static_cast<uint64>(invite->m_ulGameID)).AppID() != SteamUtils()->GetAppID()) return;
    invites[invite->m_ulSteamIDLobby] = printable(SteamFriends()->GetFriendPersonaName(CSteamID(static_cast<uint64>(invite->m_ulSteamIDUser))));
    lastRequest = -1e9;
}

void SteamNetwork::Impl::onJoinRequested(GameLobbyJoinRequested_t* request) {
    joinRequest = request->m_steamIDLobby.ConvertToUint64();
}

std::optional<uint64_t> SteamNetwork::consumeJoinRequest() {
    return impl ? std::exchange(impl->joinRequest, std::nullopt) : std::nullopt;
}

std::vector<SteamNetwork::Game> SteamNetwork::games() {
    std::vector<Game> games;
    if (!impl) return games;

    std::map<uint64_t, std::string> lobbies = impl->invites;
    const int count = SteamFriends()->GetFriendCount(k_EFriendFlagImmediate);
    for (int i = 0; i < count; ++i) {
        const CSteamID id = SteamFriends()->GetFriendByIndex(i, k_EFriendFlagImmediate);
        FriendGameInfo_t info;
        if (!SteamFriends()->GetFriendGamePlayed(id, &info) || !info.m_steamIDLobby.IsValid() ||
            info.m_gameID.AppID() != SteamUtils()->GetAppID()) continue;
        lobbies.emplace(info.m_steamIDLobby.ConvertToUint64(), printable(SteamFriends()->GetFriendPersonaName(id)));
    }

    // The data arrives later and is then kept by Steam.
    const double now = glfwGetTime();
    const bool request = now - impl->lastRequest > 3.0;
    if (request) impl->lastRequest = now;
    for (const auto& [lobby, name] : lobbies) {
        const CSteamID id(static_cast<uint64>(lobby));
        if (request) SteamMatchmaking()->RequestLobbyData(id);
        const std::string version = SteamMatchmaking()->GetLobbyData(id, VERSION_KEY);
        if (version.empty()) continue; // no answer yet, closed, or another game
        const std::string host = printable(SteamMatchmaking()->GetLobbyData(id, HOST_KEY));
        games.push_back({lobby, host.empty() ? name : host, SteamMatchmaking()->GetNumLobbyMembers(id),
                         SteamMatchmaking()->GetLobbyMemberLimit(id), version == VERSION, impl->invites.count(lobby) != 0});
    }
    return games;
}

std::unique_ptr<Connection> SteamNetwork::join(const uint64_t lobby) {
    auto link = std::make_shared<Link>();
    if (impl) {
        impl->joining = link;
        impl->lobbyEntered.Set(SteamMatchmaking()->JoinLobby(CSteamID(static_cast<uint64>(lobby))), impl.get(), &Impl::onLobbyEntered);
    } else {
        link->closed = true;
        link->reason = errorText;
    }
    return std::make_unique<SteamConnection>(link);
}

void SteamNetwork::Impl::onLobbyEntered(LobbyEnter_t* result, const bool failed) {
    const std::shared_ptr<Link> link = std::exchange(joining, nullptr);
    if (!link) return;
    const CSteamID entered(failed ? uint64{0} : result->m_ulSteamIDLobby);
    const auto fail = [&](const std::string& reason) {
        link->closed = true;
        link->reason = reason;
        if (entered.IsValid()) SteamMatchmaking()->LeaveLobby(entered);
    };
    if (failed || result->m_EChatRoomEnterResponse != k_EChatRoomEnterResponseSuccess) {
        if (!failed) invites.erase(result->m_ulSteamIDLobby);
        fail(!failed && result->m_EChatRoomEnterResponse == k_EChatRoomEnterResponseFull ? "The game is full" : "This game can't be joined any more");
        return;
    }
    if (link->closed) { // cancelled in the meantime
        SteamMatchmaking()->LeaveLobby(entered);
        return;
    }
    if (std::string(SteamMatchmaking()->GetLobbyData(entered, VERSION_KEY)) != VERSION) {
        fail("The host has a different version of the game");
        return;
    }
    SteamNetworkingIdentity host;
    host.SetSteamID(SteamMatchmaking()->GetLobbyOwner(entered));
    if (host.GetSteamID() == SteamUser()->GetSteamID()) { // the host left just now, which makes us the owner
        fail("This game can't be joined any more");
        return;
    }
    const std::vector<SteamNetworkingConfigValue_t> options = connectionOptions();
    link->lobby = entered;
    link->handle = SteamNetworkingSockets()->ConnectP2P(host, 0, static_cast<int>(options.size()), options.data());
    if (link->handle == k_HSteamNetConnection_Invalid) fail("Steam could not connect to the host");
}

#else // without Steam

struct SteamNetwork::Impl {};

SteamNetwork::SteamNetwork() : errorText("This version was built without Steam") {}
SteamNetwork::~SteamNetwork() = default;
bool SteamNetwork::available() const { return false; }
std::string SteamNetwork::playerName() const { return ""; }
void SteamNetwork::update() {}
void SteamNetwork::startHosting(bool) {}
void SteamNetwork::stopHosting() {}
SteamNetwork::Hosting SteamNetwork::hosting() const { return Hosting::Off; }
std::unique_ptr<Listener> SteamNetwork::createListener() {
    struct NoListener : Listener {
        std::vector<std::unique_ptr<Connection>> accept() override { return {}; }
    };
    return std::make_unique<NoListener>();
}
std::vector<SteamNetwork::Friend> SteamNetwork::onlineFriends() const { return {}; }
void SteamNetwork::invite(uint64_t) {}
std::vector<SteamNetwork::Game> SteamNetwork::games() { return {}; }
std::unique_ptr<Connection> SteamNetwork::join(uint64_t) { return nullptr; }
std::optional<uint64_t> SteamNetwork::consumeJoinRequest() { return std::nullopt; }

#endif
