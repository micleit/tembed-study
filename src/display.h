#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <algorithm>
#include "font.h"

class Display {
public:
    static constexpr int width = 320;
    static constexpr int height = 170;
    enum class Backlight { Off, Dim, Full };

    void begin() {
        pinMode(15, OUTPUT);
        digitalWrite(15, HIGH);
        for (int pin : {12, 13, 41}) {
            pinMode(pin, OUTPUT);
            digitalWrite(pin, HIGH);
        }
        pinMode(16, OUTPUT);
        pinMode(backlightPin, OUTPUT);
        digitalWrite(backlightPin, LOW);
        backlight = Backlight::Off;
        delay(20);
        bus.begin(11, 10, 9, -1);
        beginTransfer();
        command(0x01);
        delay(150);
        command(0x11);
        delay(120);
        // ST7789V panel timings, power and gamma from LilyGO's TFT_eSPI setup.
        command(0x13);
        command(0x36, {0x08});
        command(0xb6, {0x0a, 0x82});
        command(0xb0, {0x00, 0xe0});
        command(0x3a, {0x55});
        delay(10);
        command(0xb2, {0x0c, 0x0c, 0x00, 0x33, 0x33});
        command(0xb7, {0x35});
        command(0xbb, {0x28});
        command(0xc0, {0x0c});
        command(0xc2, {0x01, 0xff});
        command(0xc3, {0x10});
        command(0xc4, {0x20});
        command(0xc6, {0x0f});
        command(0xd0, {0xa4, 0xa1});
        command(0xe0, {0xd0, 0x00, 0x02, 0x07, 0x0a, 0x28, 0x32,
                       0x44, 0x42, 0x06, 0x0e, 0x12, 0x14, 0x17});
        command(0xe1, {0xd0, 0x00, 0x02, 0x07, 0x0a, 0x28, 0x31,
                       0x54, 0x47, 0x0e, 0x1c, 0x17, 0x1b, 0x1e});
        command(0x21);
        command(0x2a, {0, 0, 0, 239});
        command(0x2b, {0, 0, 1, 63});
        delay(120);
        command(0x29);
        delay(120);
        command(0x36, {0xa8});
        endTransfer();
    }

    void rect(int x, int y, int w, int h, uint16_t color) {
        const int left = std::max(0, x);
        const int right = std::min(int(width), x + w);
        if (left >= right) return;
        const uint16_t native = __builtin_bswap16(color);
        for (int row = std::max(0, y); row < std::min(int(height), y + h); ++row) {
            std::fill_n(pixels + row * width + left, right - left, native);
        }
    }

    void roundRect(int x, int y, int w, int h, int radius, uint16_t color) {
        radius = std::min(radius, std::min(w, h) / 2);
        rect(x, y + radius, w, h - 2 * radius, color);
        for (int row = 0; row < radius; ++row) {
            const int vertical = 2 * (radius - row) - 1;
            int reach = 0;
            for (; reach < radius; ++reach) {
                const int horizontal = 2 * reach + 1;
                if (horizontal * horizontal + vertical * vertical > 4 * radius * radius) break;
            }
            const int inset = radius - reach;
            rect(x + inset, y + row, w - 2 * inset, 1, color);
            rect(x + inset, y + h - row - 1, w - 2 * inset, 1, color);
        }
    }

    void line(int x, int y, int endX, int endY, uint16_t color) {
        const int dx = abs(endX - x);
        const int dy = -abs(endY - y);
        const int stepX = x < endX ? 1 : -1;
        const int stepY = y < endY ? 1 : -1;
        int error = dx + dy;
        for (;;) {
            rect(x, y, 1, 1, color);
            if (x == endX && y == endY) break;
            const int doubledError = 2 * error;
            if (doubledError >= dy) {
                error += dy;
                x += stepX;
            }
            if (doubledError <= dx) {
                error += dx;
                y += stepY;
            }
        }
    }

    void shadeBody(int top) {
        for (int index = top * width; index < width * height; ++index) {
            const uint16_t color = __builtin_bswap16(pixels[index]);
            pixels[index] = __builtin_bswap16(uint16_t((color & 0xf7de) >> 1));
        }
    }

    static int textWidth(const char* label, const fonts::Face& face) {
        int total = 0;
        for (; *label; ++label) {
            const auto code = static_cast<uint8_t>(*label);
            if (code >= face.first && code <= face.last) total += face.glyphs[code - face.first].advance;
        }
        return total;
    }

    void text(int x, int y, const char* label, uint16_t color, const fonts::Face& face = fonts::body) {
        for (; *label && x < width; ++label) {
            const auto code = static_cast<uint8_t>(*label);
            if (code < face.first || code > face.last) continue;
            const auto& glyph = face.glyphs[code - face.first];
            const uint8_t* alpha = face.alpha + glyph.offset;
            for (int row = 0; row < glyph.height; ++row) {
                for (int col = 0; col < glyph.width; ++col) {
                    const int index = row * glyph.width + col;
                    const uint8_t opacity = (index % 2 ? alpha[index / 2] : alpha[index / 2] >> 4) & 15;
                    if (opacity) plot(x + glyph.left + col, y + glyph.top + row, color, opacity);
                }
            }
            x += glyph.advance;
        }
    }

    void present() {
        beginTransfer();
        command(0x2a, {0, 0, 1, 63});
        command(0x2b, {0, 35, 0, 204});
        digitalWrite(41, LOW);
        digitalWrite(16, LOW);
        bus.write(0x2c);
        digitalWrite(16, HIGH);
        bus.writeBytes(reinterpret_cast<uint8_t*>(pixels), sizeof(pixels));
        digitalWrite(41, HIGH);
        endTransfer();
    }

    void setBacklight(Backlight level) {
        if (level == backlight) return;
        backlight = level;
        digitalWrite(backlightPin, LOW);
        if (level == Backlight::Off) return;

        // Reset the AW9364 pulse counter. The first rising edge enables full current.
        delay(4);
        digitalWrite(backlightPin, HIGH);
        if (level == Backlight::Dim) {
            delayMicroseconds(25);
            portENTER_CRITICAL(&backlightMux);
            for (int pulse = 0; pulse < 12; ++pulse) {
                digitalWrite(backlightPin, LOW);
                delayMicroseconds(3);
                digitalWrite(backlightPin, HIGH);
                delayMicroseconds(3);
            }
            portEXIT_CRITICAL(&backlightMux);
        }
    }

    void sleep() {
        setBacklight(Backlight::Off);
        beginTransfer();
        command(0x28); // Display off.
        command(0x10); // Sleep in.
        endTransfer();
        delay(120);
    }

private:
    static constexpr int backlightPin = 21;
    Backlight backlight = Backlight::Off;
    portMUX_TYPE backlightMux = portMUX_INITIALIZER_UNLOCKED;
    SPIClass bus{FSPI};
    alignas(4) uint16_t pixels[width * height];

    void plot(int x, int y, uint16_t color, uint8_t opacity) {
        if (unsigned(x) >= width || unsigned(y) >= height) return;
        auto& pixel = pixels[y * width + x];
        if (opacity == 15) {
            pixel = __builtin_bswap16(color);
            return;
        }
        const uint16_t below = __builtin_bswap16(pixel);
        const int inverse = 15 - opacity;
        const int red = ((color >> 11) * opacity + (below >> 11) * inverse + 7) / 15;
        const int green = (((color >> 5) & 63) * opacity + ((below >> 5) & 63) * inverse + 7) / 15;
        const int blue = ((color & 31) * opacity + (below & 31) * inverse + 7) / 15;
        pixel = __builtin_bswap16(uint16_t((red << 11) | (green << 5) | blue));
    }

    void beginTransfer() {
        // The verified LilyGO recovery image uses the ESP32-S3 SPI2 host and mode 3.
        bus.beginTransaction(SPISettings(80000000, MSBFIRST, SPI_MODE3));
    }

    void endTransfer() {
        bus.endTransaction();
    }

    void command(uint8_t value, std::initializer_list<uint8_t> arguments = {}) {
        digitalWrite(16, LOW);
        digitalWrite(41, LOW);
        bus.write(value);
        digitalWrite(41, HIGH);
        digitalWrite(16, HIGH);
        if (arguments.size()) {
            digitalWrite(41, LOW);
            for (uint8_t argument : arguments) bus.write(argument);
            digitalWrite(41, HIGH);
        }
    }
};
