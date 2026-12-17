#include "Update/Updater.h"
#include "Version.h"
#include "Menu.h"
#include "Paths.h"

#include <algorithm>
#include <cmath>
#include <fstream>

#include <GLFW/glfw3.h>

#include "Game.h"
#include "Graphics/TextRenderer.h"
#include "Render/Gfx.h"

namespace {
    std::string settingsFile() { return Paths::save("multiplayer.txt"); }
    constexpr size_t MAX_NAME = 16; // same as the servers
    constexpr size_t MAX_ADDRESS = 64;

#ifdef __APPLE__
    constexpr int SHORTCUT_KEY = GLFW_MOD_SUPER;
#else
    constexpr int SHORTCUT_KEY = GLFW_MOD_CONTROL;
#endif

    constexpr float BUTTON_HEIGHT = 60.0f;
    constexpr float ROW = 78.0f;
    constexpr float TEXT_SCALE = 1.5f; // font pixels of 3 units: capitals are 21 high
    constexpr float NOTE_SCALE = 1.25f;
    constexpr unsigned char WHITE_PIXEL[4] = {255, 255, 255, 255};

    const glm::vec3 WHITE(1.0f);
    const glm::vec3 GREY(0.65f);
    const glm::vec3 NOTE(0.9f);
    const glm::vec3 YELLOW(1.0f, 1.0f, 0.63f);
}

Menu::Menu(Game& game) : game(game), white(WHITE_PIXEL, 1, 1) {
    loadSettings();
}

void Menu::loadSettings() {
    std::ifstream file(settingsFile());
    std::getline(file, playerName);
    std::getline(file, address);
    playerName = playerName.substr(0, MAX_NAME);
    address = address.substr(0, MAX_ADDRESS);
}

void Menu::saveSettings() const {
    std::ofstream file(settingsFile(), std::ios::trunc);
    file << playerName << "\n" << address << "\n";
}

void Menu::open(const Screen newScreen) {
    screen = newScreen;
    scrollRow = 0;
    focus = screen == Screen::JoinAddress ? &address : nullptr;
    layout();
    game.updateCursor();
}

void Menu::showMessage(const std::string& text, const bool wasPlaying) {
    message = text;
    messageTitle = wasPlaying ? "Disconnected" : "Could not join";
    open(Screen::Message);
}

// ---------------------------------------------------------------------------
// Screens
// ---------------------------------------------------------------------------
// A newer release: a note and a button that installs it and restarts.
void Menu::addUpdateWidgets(const float y) {
    Updater& updater = Updater::instance();
    switch (updater.state()) {
        case Updater::State::Available:
            notes.push_back("CraftMine " + updater.latestVersion() + " is available");
            addButton("Update and Restart", y, [&updater] { updater.install(); });
            break;
        case Updater::State::Downloading:
            notes.push_back("Downloading CraftMine " + updater.latestVersion() + "...");
            addButton("Updating...", y, [] {}, false);
            break;
        case Updater::State::Installed:
            notes.push_back("Starting CraftMine " + updater.latestVersion() + "...");
            break;
        case Updater::State::Failed:
            notes.push_back("Update failed: " + updater.error());
            break;
        default:
            break;
    }
}

void Menu::addButton(const std::string& label, const float y, std::function<void()> action, const bool enabled, const float x, const float width) {
    Widget widget;
    widget.label = label;
    widget.center = {windowSize.x * 0.5f + x, y};
    widget.size = {width, BUTTON_HEIGHT};
    widget.enabled = enabled;
    widget.action = std::move(action);
    widgets.push_back(std::move(widget));
}

void Menu::addField(const std::string& label, const float y, std::string& value, const size_t maxLength) {
    Widget widget;
    widget.label = label;
    widget.center = {windowSize.x * 0.5f, y};
    widget.size = {600.0f, BUTTON_HEIGHT};
    widget.value = &value;
    widget.maxLength = maxLength;
    widgets.push_back(std::move(widget));
}

void Menu::layout() {
    widgets.clear();
    notes.clear();
    title.clear();
    const SteamNetwork& steam = *game.steam;
    switch (screen) {
        case Screen::None:
            break;
        case Screen::Main:
            title = "CraftMine";
            addButton("Singleplayer", 480.0f, [this] { game.startSingleplayer(); }, true, -155.0f, 290.0f);
            addButton("New World", 480.0f, [this] { open(Screen::NewWorld); }, true, 155.0f, 290.0f);
            addButton("Multiplayer", 480.0f + ROW, [this] { open(Screen::Multiplayer); });
            addButton("Quit", 480.0f + 2.5f * ROW, [this] { game.quit(); });
            addUpdateWidgets(480.0f + 3.7f * ROW);
            break;
        case Screen::Multiplayer: {
            title = "Multiplayer";
            if (!steam.available()) notes.push_back(steam.error() + ": no games with Steam friends");
            const bool named = !playerName.empty();
            addField("Your name", 440.0f, playerName, MAX_NAME);
            addButton("Host & Play", 440.0f + 1.5f * ROW, [this] { open(Screen::Host); }, named);
            addButton("Join Friend", 440.0f + 2.5f * ROW, [this] { open(Screen::JoinFriend); }, named && steam.available());
            addButton("Join by IP", 440.0f + 3.5f * ROW, [this] { open(Screen::JoinAddress); }, named);
            addButton("Back", 440.0f + 5.0f * ROW, [this] { goBack(); });
            break;
        }
        case Screen::Host:
            layoutHost();
            break;
        case Screen::JoinFriend:
            layoutJoinFriend();
            break;
        case Screen::JoinAddress:
            title = "Join by IP";
            addField("Server address", 480.0f, address, MAX_ADDRESS);
            addButton("Join", 480.0f + 1.5f * ROW, [this] { joinAddress(); }, !address.empty());
            addButton("Back", 480.0f + 2.5f * ROW, [this] { goBack(); });
            break;
        case Screen::Connecting:
            title = "Connecting" + std::string(1 + static_cast<size_t>(glfwGetTime() * 2.0) % 3, '.');
            addButton("Cancel", 620.0f, [this] { goBack(); });
            break;
        case Screen::NewWorld:
            title = "New World";
            notes.push_back("A new world with beta style terrain and a random seed.");
            notes.push_back("The current world is kept: its save folder is renamed to save-backup-<date>.");
            addButton("Create", 560.0f, [this] { game.startNewWorld(); });
            addButton("Back", 560.0f + ROW, [this] { goBack(); });
            break;
        case Screen::Message:
            title = messageTitle;
            notes.push_back(message);
            addButton("Back to Menu", 620.0f, [this] { goBack(); });
            break;
        case Screen::Pause: {
            title = "Game Menu";
            const SteamNetwork::Hosting hosting = steam.hosting();
            addButton("Resume", 420.0f, [this] { close(); });
            if (game.isGuest()) {
                notes.push_back("Playing in the world of another player");
            } else if (hosting == SteamNetwork::Hosting::Open) {
                addButton("Invite Friends", 420.0f + ROW, [this] { open(Screen::Invite); });
            } else {
                addButton(hosting == SteamNetwork::Hosting::Starting ? "Opening..." : "Open to Friends", 420.0f + ROW,
                          [this] { open(Screen::Host); }, hosting != SteamNetwork::Hosting::Starting && !playerName.empty());
            }
            addButton(game.isGuest() ? "Disconnect" : "Save & Quit to Menu", 420.0f + 2.5f * ROW, [this] { game.returnToMenu(); });
            break;
        }
        case Screen::Invite:
            layoutInvite();
            break;
    }
}

void Menu::layoutHost() {
    title = "Host & Play";
    const SteamNetwork& steam = *game.steam;
    if (!steam.available()) steamAccess = SteamAccess::Off;
    notes.push_back("Others join your singleplayer world while you play");
    if (!steam.available()) notes.push_back(steam.error());

    const char* const access[] = {"Friends can join", "Invited friends only", "Off"};
    addButton(std::string("Steam: ") + access[static_cast<int>(steamAccess)], 450.0f, [this] {
        steamAccess = static_cast<SteamAccess>((static_cast<int>(steamAccess) + 1) % 3);
    }, steam.available());
    addButton(std::string("Local network: ") + (lan ? "On" : "Off"), 450.0f + ROW, [this] { lan = !lan; }, !game.isOpenToLan());
    addButton("Start", 450.0f + 2.5f * ROW, [this] {
        Game::HostOptions options;
        options.steam = steamAccess != SteamAccess::Off;
        options.friendsCanJoin = steamAccess == SteamAccess::Friends;
        options.lan = lan;
        game.startHosting(options);
    }, steamAccess != SteamAccess::Off || lan);
    addButton("Back", 450.0f + 3.5f * ROW, [this] { goBack(); });
}

void Menu::layoutJoinFriend() {
    title = "Join Friend";
    const std::vector<SteamNetwork::Game> games = game.steam->games();
    if (games.empty()) {
        notes.push_back("No friend is hosting a game right now.");
        notes.push_back("Invites appear here too.");
    }
    scrollRow = std::clamp(scrollRow, 0, std::max(static_cast<int>(games.size()) - MAX_ROWS, 0));
    float y = 330.0f;
    for (size_t i = static_cast<size_t>(scrollRow); i < games.size() && i < static_cast<size_t>(scrollRow + MAX_ROWS); ++i) {
        const SteamNetwork::Game& entry = games[i];
        std::string label = entry.host;
        if (entry.players > 0) label += "  " + std::to_string(entry.players) + "/" + std::to_string(entry.maxPlayers);
        if (entry.invited) label += "  (invite)";
        if (!entry.sameVersion) label += "  (other version)";
        addButton(label, y, [this, lobby = entry.lobby] { game.joinLobby(lobby); }, entry.sameVersion, 0.0f, 800.0f);
        y += ROW;
    }
    addButton("Back", 960.0f, [this] { goBack(); });
}

void Menu::layoutInvite() {
    title = "Invite Friends";
    const std::vector<SteamNetwork::Friend> friends = game.steam->onlineFriends();
    if (friends.empty()) notes.push_back("No friends are online.");
    scrollRow = std::clamp(scrollRow, 0, std::max(static_cast<int>(friends.size()) - MAX_ROWS, 0));
    float y = 330.0f;
    for (size_t i = static_cast<size_t>(scrollRow); i < friends.size() && i < static_cast<size_t>(scrollRow + MAX_ROWS); ++i) {
        addButton(friends[i].name + (friends[i].invited ? "  (invited)" : ""), y,
                  [this, id = friends[i].id] { game.steam->invite(id); }, true, 0.0f, 800.0f);
        y += ROW;
    }
    addButton("Back", 960.0f, [this] { goBack(); });
}

void Menu::goBack() {
    switch (screen) {
        case Screen::Multiplayer:
            open(Screen::Main);
            break;
        case Screen::Host:
            open(game.isPlaying() ? Screen::Pause : Screen::Multiplayer);
            break;
        case Screen::JoinFriend:
        case Screen::JoinAddress:
            open(Screen::Multiplayer);
            break;
        case Screen::Connecting:
            game.returnToMenu();
            open(Screen::Multiplayer);
            break;
        case Screen::Message:
        case Screen::NewWorld:
            open(Screen::Main);
            break;
        case Screen::Pause:
            close();
            break;
        case Screen::Invite:
            open(Screen::Pause);
            break;
        default:
            break;
    }
}

void Menu::joinAddress() {
    if (!address.empty()) game.joinAddress(address);
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
bool Menu::Widget::contains(const glm::vec2 point) const {
    const glm::vec2 offset = glm::abs(point - center);
    return offset.x <= size.x * 0.5f && offset.y <= size.y * 0.5f;
}

void Menu::moveCursor(const glm::vec2 position) { cursor = position; }

void Menu::click() {
    layout();
    const glm::vec2 point = cursor * windowSize;
    focus = nullptr;
    for (const Widget& widget : widgets) {
        if (!widget.enabled || !widget.contains(point)) continue;
        if (widget.value != nullptr) {
            focus = widget.value;
            return;
        }
        // The action may replace the widgets.
        const std::function<void()> action = widget.action;
        action();
        return;
    }
}

void Menu::scroll(const float amount) {
    if (amount != 0.0f) scrollRow += amount > 0.0f ? -1 : 1;
}

void Menu::typeCharacter(const unsigned int codepoint) {
    if (focus == nullptr || codepoint < 32 || codepoint >= 127) return;
    if (focus == &address && codepoint == ' ') return;
    if (focus->size() >= (focus == &playerName ? MAX_NAME : MAX_ADDRESS)) return;
    *focus += static_cast<char>(codepoint);
    saveSettings();
}

void Menu::pressKey(const int key, const int action, const int mods, const char* clipboard) {
    if (action == GLFW_RELEASE) return;
    if (focus != nullptr) {
        if (key == GLFW_KEY_BACKSPACE) {
            if (!focus->empty()) focus->pop_back();
            if ((mods & SHORTCUT_KEY) != 0) focus->clear();
            saveSettings();
            return;
        }
        if (key == GLFW_KEY_V && (mods & SHORTCUT_KEY) != 0 && clipboard != nullptr) {
            for (const char* c = clipboard; *c != '\0'; ++c) typeCharacter(static_cast<unsigned char>(*c));
            return;
        }
    }
    if (action != GLFW_PRESS) return;
    if (key == GLFW_KEY_ESCAPE) goBack();
    else if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) {
        if (screen == Screen::JoinAddress) joinAddress();
        else if (screen == Screen::Message) goBack();
        else focus = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
glm::vec2 Menu::toClip(const glm::vec2 point) const {
    return {point.x / windowSize.x * 2.0f - 1.0f, 1.0f - point.y / windowSize.y * 2.0f};
}

void Menu::fill(const glm::vec2 min, const glm::vec2 max, const glm::vec4& color) const {
    const glm::vec2 a = toClip(min), b = toClip(max);
    gfx::drawText({{a.x, a.y, 0.5f, 0.5f}, {b.x, a.y, 0.5f, 0.5f}, {b.x, b.y, 0.5f, 0.5f},
                   {b.x, b.y, 0.5f, 0.5f}, {a.x, b.y, 0.5f, 0.5f}, {a.x, a.y, 0.5f, 0.5f}}, color, white);
}

void Menu::drawText(const TextRenderer& text, const std::string& line, const float x, const float y, const float scale, const glm::vec3& color) const {
    // Text has its own units, which don't shrink with small windows.
    const float unit = static_cast<float>(text.layoutHeight()) / windowSize.y;
    text.renderTextShadowed(line, x * unit, y * unit, color, 1.0f, scale * unit);
}

void Menu::drawCentered(const TextRenderer& text, const std::string& line, const float y, const float scale, const glm::vec3& color) const {
    drawText(text, line, (windowSize.x - text.measureTextWidth(line, scale)) * 0.5f, y, scale, color);
}

// The button images of gui.png are 200 x 20 pixels: disabled, normal, under the cursor. Other widths
// are put together from the left and the right end.
void Menu::drawButton(const Widget& widget, const Texture& gui) const {
    const bool hovered = widget.contains(cursor * windowSize);
    const float row = !widget.enabled ? 46.0f : hovered ? 86.0f : 66.0f;
    const float scale = widget.size.y / 20.0f;
    const float half = std::min(widget.size.x * 0.5f / scale, 100.0f);

    std::vector<glm::vec2> positions, uvs;
    const auto quad = [&](const float left, const float right, const float u0, const float u1) {
        const glm::vec2 a = toClip({left, widget.center.y - widget.size.y * 0.5f});
        const glm::vec2 b = toClip({right, widget.center.y + widget.size.y * 0.5f});
        const glm::vec2 t0 = glm::vec2(u0, row) / 256.0f, t1 = glm::vec2(u1, row + 20.0f) / 256.0f;
        positions.insert(positions.end(), {{a.x, a.y}, {b.x, a.y}, {b.x, b.y}, {b.x, b.y}, {a.x, b.y}, {a.x, a.y}});
        uvs.insert(uvs.end(), {{t0.x, t0.y}, {t1.x, t0.y}, {t1.x, t1.y}, {t1.x, t1.y}, {t0.x, t1.y}, {t0.x, t0.y}});
    };
    const float left = widget.center.x - widget.size.x * 0.5f, right = widget.center.x + widget.size.x * 0.5f;
    const float end = half * scale;
    quad(left, left + end, 0.0f, half);
    if (left + end < right - end) quad(left + end, right - end, 50.0f, 50.0f + (right - left - 2.0f * end) / scale);
    quad(right - end, right, 200.0f - half, 200.0f);
    gfx::drawUI(gfx::Buffer(positions), gfx::Buffer(uvs), static_cast<int>(positions.size()), gui);
}

void Menu::render(const TextRenderer& text, const Texture& gui, const int width, const int height) {
    if (!isOpen() || width <= 0 || height <= 0) return;
    windowSize = {HEIGHT * static_cast<float>(width) / static_cast<float>(height), HEIGHT};
    layout();

    fill({0.0f, 0.0f}, windowSize, {0.0f, 0.0f, 0.0f, game.isPlaying() ? 0.55f : 0.25f});

    const bool list = screen == Screen::JoinFriend || screen == Screen::Invite;
    const float titleScale = screen == Screen::Main ? 7.0f : 3.5f;
    float y = list ? 170.0f : 260.0f;
    drawCentered(text, title, y, titleScale, WHITE);
    y += list ? 60.0f : 70.0f;
    for (const std::string& note : notes) {
        drawCentered(text, note, y, NOTE_SCALE, NOTE);
        y += 36.0f;
    }

    if (screen == Screen::Main) drawText(text, std::string("CraftMine ") + Version::CURRENT, 14.0f, windowSize.y - 16.0f, 1.0f, GREY);

    for (const Widget& widget : widgets) {
        const float baseline = widget.center.y + 10.5f; // centres the capitals
        if (widget.value != nullptr) {
            const glm::vec2 min = widget.center - widget.size * 0.5f, max = widget.center + widget.size * 0.5f;
            const bool focused = focus == widget.value;
            const glm::vec3 border = focused ? WHITE : GREY;
            fill(min - 3.0f, max + 3.0f, glm::vec4(border, 1.0f));
            fill(min, max, {0.0f, 0.0f, 0.0f, 1.0f});
            drawText(text, widget.label, min.x, min.y - 14.0f, 1.0f, NOTE);
            const bool blink = focused && std::fmod(glfwGetTime(), 1.0) < 0.5;
            // Show the end of text that is too long.
            std::string shown = *widget.value;
            while (text.measureTextWidth(shown + "_", TEXT_SCALE) > widget.size.x - 30.0f) shown.erase(0, 1);
            drawText(text, shown + (blink ? "_" : ""), min.x + 15.0f, baseline, TEXT_SCALE, WHITE);
        } else {
            drawButton(widget, gui);
            const bool hovered = widget.contains(cursor * windowSize);
            const glm::vec3 color = !widget.enabled ? GREY : hovered ? YELLOW : WHITE;
            drawText(text, widget.label, widget.center.x - text.measureTextWidth(widget.label, TEXT_SCALE) * 0.5f, baseline, TEXT_SCALE, color);
        }
    }
}
