#pragma once

#include "display.h"

namespace ui {
constexpr uint16_t rgb(int red, int green, int blue) {
    return uint16_t((red >> 3) << 11 | (green >> 2) << 5 | (blue >> 3));
}

constexpr auto background = rgb(11, 18, 22);
constexpr auto surface = rgb(23, 34, 40);
constexpr auto raised = rgb(34, 49, 55);
constexpr auto border = rgb(46, 63, 70);
constexpr auto selected = rgb(22, 50, 46);
constexpr auto ink = rgb(237, 247, 244);
constexpr auto muted = rgb(170, 190, 193);
constexpr auto disabled = rgb(113, 131, 137);
constexpr auto accent = rgb(120, 225, 192);
constexpr auto amber = rgb(255, 198, 100);
constexpr auto focus = rgb(249, 211, 115);
constexpr auto shortBreak = rgb(143, 224, 147);
constexpr auto longBreak = rgb(137, 192, 251);
constexpr int left = 12;
constexpr int right = 308;
constexpr int contentWidth = right - left;

enum class Icon { Cards, Timer, Settings, Sleep, Focus };

inline void rightText(Display& display, int rightEdge, int y, const char* text, uint16_t color,
                      const fonts::Face& face = fonts::body) {
    display.text(rightEdge - Display::textWidth(text, face), y, text, color, face);
}

inline void centerText(Display& display, int center, int y, const char* text, uint16_t color,
                       const fonts::Face& face = fonts::body) {
    display.text(center - Display::textWidth(text, face) / 2, y, text, color, face);
}

inline void frame(Display& display, int x, int y, int w, int h, int radius, uint16_t fill,
                  uint16_t outline) {
    display.roundRect(x, y, w, h, radius, outline);
    display.roundRect(x + 1, y + 1, w - 2, h - 2, radius - 1, fill);
}

inline void icon(Display& display, Icon type, int x, int y, uint16_t color, uint16_t fill) {
    switch (type) {
    case Icon::Cards:
        frame(display, x + 5, y + 2, 14, 12, 2, fill, color);
        frame(display, x + 1, y + 6, 14, 12, 2, fill, color);
        display.rect(x + 4, y + 10, 8, 1, color);
        display.rect(x + 4, y + 13, 5, 1, color);
        break;
    case Icon::Timer:
        display.rect(x + 7, y + 1, 6, 2, color);
        display.rect(x + 9, y + 2, 2, 3, color);
        frame(display, x + 3, y + 4, 14, 14, 7, fill, color);
        display.line(x + 10, y + 7, x + 10, y + 11, color);
        display.line(x + 10, y + 11, x + 13, y + 12, color);
        break;
    case Icon::Settings:
        for (int i = 0; i < 3; ++i) {
            const int row = y + 4 + 5 * i;
            const int offset = i % 2 == 0 ? 6 : 12;
            display.rect(x + 2, row, 16, 1, color);
            display.roundRect(x + offset - 1, row - 2, 3, 5, 1, color);
        }
        break;
    case Icon::Sleep:
        display.roundRect(x + 2, y + 2, 15, 15, 7, color);
        display.roundRect(x + 7, y, 14, 14, 7, fill);
        break;
    case Icon::Focus:
        frame(display, x + 2, y + 2, 16, 16, 8, fill, color);
        frame(display, x + 6, y + 6, 8, 8, 4, fill, color);
        display.roundRect(x + 9, y + 9, 2, 2, 1, color);
        break;
    }
}

inline void chevron(Display& display, int x, int y, uint16_t color) {
    display.line(x, y, x + 4, y + 4, color);
    display.line(x + 4, y + 4, x, y + 8, color);
}

inline void tile(Display& display, int x, int y, int w, int h, Icon symbol,
                 const char* title, bool active, const char* detail = nullptr) {
    const uint16_t fill = active ? selected : surface;
    const uint16_t iconFill = active ? rgb(28, 67, 58) : raised;
    frame(display, x, y, w, h, 8, fill, active ? accent : border);
    display.roundRect(x + 10, y + h / 2 - 14, 28, 28, 7, iconFill);
    icon(display, symbol, x + 14, y + h / 2 - 10, active ? accent : muted, iconFill);
    display.text(x + 48, y + h / 2 - (detail ? 17 : 9), title, ink, fonts::label);
    if (detail) display.text(x + 48, y + h / 2 + 3, detail, muted, fonts::small);
    if (active) chevron(display, x + w - 15, y + h / 2 - 4, accent);
}

inline void footer(Display& display, const char* hint) {
    display.rect(left, 147, contentWidth, 1, border);
    display.text(left, 151, hint, muted, fonts::small);
}

inline void scrollbar(Display& display, int y, int height, int top, int visible, int total) {
    if (visible >= total) return;
    const int thumbHeight = height * visible / total;
    const int offset = (height - thumbHeight) * top / (total - visible);
    display.roundRect(312, y, 2, height, 1, border);
    display.roundRect(312, y + offset, 2, thumbHeight, 1, muted);
}

inline void button(Display& display, int x, int y, int w, const char* label, bool primary) {
    frame(display, x, y, w, 29, 6, primary ? accent : raised, primary ? accent : border);
    centerText(display, x + w / 2, y + 5, label, primary ? background : ink, fonts::small);
}
} // namespace ui
