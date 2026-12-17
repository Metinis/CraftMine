#ifndef CRAFTMINE_MENU_H
#define CRAFTMINE_MENU_H
#pragma once

#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "Graphics/Texture.h"

class Game;
class TextRenderer;

// The main menu and the menu in the game (Esc). Screens are lists of buttons and text fields that
// are laid out anew every frame, so they always show the current state of the game and of Steam.
// Coordinates have the origin at the top left; the window is always 1080 units high.
class Menu {
public:
    explicit Menu(Game& game);

    enum class Screen { None, Main, Multiplayer, Host, JoinFriend, JoinAddress, Connecting, Message, Pause, Invite, NewWorld };
    void open(Screen newScreen);
    void close() { open(Screen::None); }
    void showMessage(const std::string& text, bool wasPlaying); // why a session ended; leads to the main menu
    bool isOpen() const { return screen != Screen::None; }

    void render(const TextRenderer& text, const Texture& gui, int width, int height);

    // Input, only while open. The cursor position is relative to the window (0..1).
    void moveCursor(glm::vec2 position);
    void click();
    void scroll(float amount);
    void typeCharacter(unsigned int codepoint);
    void pressKey(int key, int action, int mods, const char* clipboard);

    // Kept in save/multiplayer.txt once changed in the menu.
    std::string playerName;
    std::string address;

private:
    static constexpr float HEIGHT = 1080.0f;
    static constexpr int MAX_ROWS = 7; // of a list

    struct Widget {
        std::string label;
        glm::vec2 center;
        glm::vec2 size;
        bool enabled = true;
        std::function<void()> action;  // buttons
        std::string* value = nullptr;  // text fields
        size_t maxLength = 0;
        bool contains(glm::vec2 point) const;
    };

    Game& game;
    Screen screen = Screen::None;
    std::vector<Widget> widgets;
    std::string title;
    std::vector<std::string> notes; // small text under the title
    std::string message;
    std::string messageTitle;
    std::string* focus = nullptr; // text field being edited

    glm::vec2 windowSize{1920.0f, HEIGHT};
    glm::vec2 cursor{0.5f};
    int scrollRow = 0;

    // Host screen
    enum class SteamAccess { Friends, Invited, Off };
    SteamAccess steamAccess = SteamAccess::Friends;
    bool lan = false;

    Texture white;

    void layout();
    void layoutHost();
    void layoutJoinFriend();
    void layoutInvite();
    void addButton(const std::string& label, float y, std::function<void()> action, bool enabled = true, float x = 0.0f, float width = 600.0f);
    void addUpdateWidgets(float y);
    void addField(const std::string& label, float y, std::string& value, size_t maxLength);
    void goBack();
    void confirm();
    void joinAddress();

    void loadSettings();
    void saveSettings() const;

    void drawText(const TextRenderer& text, const std::string& line, float x, float y, float scale, const glm::vec3& color) const;
    void drawCentered(const TextRenderer& text, const std::string& line, float y, float scale, const glm::vec3& color) const;
    void drawButton(const Widget& widget, const Texture& gui) const;
    void fill(glm::vec2 min, glm::vec2 max, const glm::vec4& color) const;
    glm::vec2 toClip(glm::vec2 point) const;
};

#endif //CRAFTMINE_MENU_H
