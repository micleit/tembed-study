#include <Arduino.h>
#include <Preferences.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <esp_sleep.h>
#include <driver/rtc_io.h>
#include <esp_attr.h>
#include <esp32-hal-rmt.h>
#include <soc/gpio_struct.h>
#include "battery_gauge.h"
#include "display.h"
#include "remote.h"
#include "timer_sound.h"
#include "ui.h"

std::atomic<uint32_t> Remote::link{Remote::noLink};
RTC_NOINIT_ATTR volatile AnkiReportStage ankiReportStage;

namespace {
RTC_NOINIT_ATTR uint32_t ankiTraceMagic;
constexpr uint32_t traceMagic = 0x414e4b49;
AnkiReportStage previousAnkiStage = AnkiReportStage::Idle;
const char* reportStageName(AnkiReportStage stage);

enum class Screen { Home, Anki, Timers, Configure, Countdown, Settings };
enum class Phase { Single, Focus, ShortBreak, LongBreak };
enum class Status { Ready, Running, Paused, Finished };
enum class Prompt { None, Skip, End, Next, ExitAnki };
enum class SoundMode : uint8_t { Off, Once, UntilButton };
enum class RingAlert : uint8_t { UntilButton, FiveSeconds, Off };
constexpr const char* soundOptions[] = {"Off", "One chime", "Until button"};
constexpr auto soundOptionCount = sizeof(soundOptions) / sizeof(soundOptions[0]);
constexpr const char* ringOptions[] = {"Until button", "5 seconds", "Off"};
constexpr auto ringOptionCount = sizeof(ringOptions) / sizeof(ringOptions[0]);
constexpr struct DimOption {
    const char* label;
    uint32_t timeoutMs;
} dimOptions[] = {{"Off", 0}, {"30 seconds", 30000}, {"1 minute", 60000}, {"2 minutes", 120000}};
constexpr auto dimOptionCount = sizeof(dimOptions) / sizeof(dimOptions[0]);
constexpr uint8_t defaultDimOption = 1;
uint8_t dimAfter = defaultDimOption;
uint32_t lastActivity = 0;
bool screenDimmed = false;
BatteryGauge battery;
Display display;
Remote remote;
TimerSound timerSound;
Preferences settings;
SoundMode soundMode = SoundMode::Off;
bool countdownRing = false;
constexpr int minRingBrightness = 10;
constexpr int maxRingBrightness = 100;
constexpr int ringBrightnessStep = 5;
int ringBrightness = maxRingBrightness;
RingAlert ringAlert = RingAlert::UntilButton;
Screen screen = Screen::Home;
Phase phase = Phase::Single;
Status status = Status::Ready;

constexpr int minute = 60;
constexpr int maxTimerSeconds = 99 * minute + 59;
int focusMinutes = 25;
int breakMinutes = 5;
int longBreakMinutes = 15;
int focusPerCycle = 4;
int focusSession = 1;
constexpr int maxFocusPerCycle = 12;
int timerSeconds = 5 * minute;
int row = 0;
bool ankiReady = false;
bool ankiWithPomodoro = false;
bool editing = false;
bool dirty = true;
int64_t deadline = 0;
int64_t remaining = 0;
int64_t phaseLengthMs = 0;
int lastSeconds = -1;
constexpr uint32_t doubleClickMs = 350;
constexpr uint32_t holdForAnkiMs = 700;
bool dialHoldPending = false;
uint32_t dialHeldAt = 0;
bool backPending = false;
Prompt prompt = Prompt::None;
bool alarmActive = false;
int64_t nextChimeAt = 0;
constexpr int repeatChimeMs = 1000;
constexpr int dialLedCount = 8;
constexpr int ledLevels = 20;
constexpr int fullRing = dialLedCount * ledLevels;
uint32_t backPressedAt = 0;
rmt_obj_t* dialLights = nullptr;

struct Button {
    explicit Button(int gpio) : pin(gpio) {}

    int pin;
    bool raw = false;
    bool stable = false;
    uint32_t changed = 0;

    bool pressed() {
        const bool down = digitalRead(pin) == LOW;
        if (down != raw) {
            raw = down;
            changed = millis();
        }
        if (raw == stable || millis() - changed < 25) return false;
        stable = raw;
        return stable;
    }
};

Button selectButton{0};
constexpr gpio_num_t wakeButtonPin = GPIO_NUM_6;
Button backButton{wakeButtonPin};

int dialPosition = 0;
int quarterSteps = 0;
std::atomic<int> dialSteps{0};

int IRAM_ATTR dialPins() {
    const uint32_t pins = GPIO.in;
    return ((pins >> 4) & 1) * 2 + ((pins >> 5) & 1);
}

void IRAM_ATTR readDial() {
    const int current = dialPins();
    const int changed = dialPosition ^ current;
    if (changed == 0) return;
    if (changed == 3) {
        quarterSteps = 0;
    } else {
        quarterSteps += ((dialPosition & 1) == ((current >> 1) & 1)) ? 1 : -1;
        if (current == 0 || current == 3) {
            if (quarterSteps >= 2) dialSteps.fetch_add(1, std::memory_order_relaxed);
            if (quarterSteps <= -2) dialSteps.fetch_sub(1, std::memory_order_relaxed);
            quarterSteps = 0;
        }
    }
    dialPosition = current;
}

const char* phaseName(Phase value) {
    if (value == Phase::Single) return "Countdown";
    if (value == Phase::Focus) return "Focus";
    return value == Phase::ShortBreak ? "Short break" : "Long break";
}

uint16_t phaseColor(Phase value) {
    if (value == Phase::Focus) return ui::focus;
    if (value == Phase::ShortBreak) return ui::shortBreak;
    if (value == Phase::LongBreak) return ui::longBreak;
    return ui::accent;
}

void drawCycleProgress() {
    const int current = (focusSession - 1) * 2 + (phase == Phase::Focus ? 0 : 1);
    const int units = focusPerCycle * 5 + 1;
    int offset = 0;
    for (int index = 0; index < focusPerCycle * 2; ++index) {
        const bool isFocus = index % 2 == 0;
        const bool isLongBreak = index == focusPerCycle * 2 - 1;
        const int size = isFocus || isLongBreak ? 3 : 2;
        const int left = ui::left + offset * ui::contentWidth / units;
        offset += size;
        const int width = ui::left + offset * ui::contentWidth / units - left - 3;
        const auto segment = isFocus ? Phase::Focus : isLongBreak ? Phase::LongBreak : Phase::ShortBreak;
        const auto color = phaseColor(segment);
        if (index > current) {
            ui::frame(display, left, 132, width, 7, 2, ui::background, color);
        } else {
            display.roundRect(left, 132, width, 7, 2, color);
        }
        if (index == current) display.rect(left, 141, width, 1, ui::ink);
    }
}

Phase nextPhase() {
    if (phase == Phase::Focus) {
        return focusSession == focusPerCycle ? Phase::LongBreak : Phase::ShortBreak;
    }
    return Phase::Focus;
}

int duration() {
    if (phase == Phase::Single) return timerSeconds;
    if (phase == Phase::Focus) return minute * focusMinutes;
    return minute * (phase == Phase::ShortBreak ? breakMinutes : longBreakMinutes);
}

int64_t nowMs() { return esp_timer_get_time() / 1000; }

int64_t remainingMs(int64_t now) {
    return status == Status::Running ? std::max<int64_t>(0, deadline - now) : remaining;
}

int secondsLeft() {
    return (remainingMs(nowMs()) + 999) / 1000;
}

bool timerVisible() {
    return screen == Screen::Countdown || ankiWithPomodoro;
}

void open(Screen next) {
    ankiWithPomodoro = false;
    dialHoldPending = false;
    backPending = false;
    prompt = Prompt::None;
    alarmActive = false;
    screen = next;
    row = 0;
    editing = false;
    dirty = true;
}

void saveSettings() {
    settings.putUInt("focus", focusMinutes);
    settings.putUInt("break", breakMinutes);
    settings.putUInt("longBreak", longBreakMinutes);
    settings.putUInt("focusCount", focusPerCycle);
    settings.putUInt("timer", timerSeconds);
}

void start() {
    deadline = nowMs() + remaining;
    alarmActive = false;
    status = Status::Running;
}

void startPhase() {
    phaseLengthMs = int64_t(duration()) * 1000;
    remaining = phaseLengthMs;
    start();
}

void enterAnki(bool withPomodoro) {
    ankiReportStage = AnkiReportStage::RemoteOpen;
    ankiReady = remote.begin();
    open(Screen::Anki);
    ankiWithPomodoro = withPomodoro;
}

void advancePhase() {
    switch (phase) {
    case Phase::Single: break;
    case Phase::Focus:
        phase = nextPhase();
        break;
    case Phase::ShortBreak:
        ++focusSession;
        phase = Phase::Focus;
        break;
    case Phase::LongBreak:
        focusSession = 1;
        phase = Phase::Focus;
        break;
    }
}

int startRow() { return phase == Phase::Single ? 2 : 4; }

constexpr uint8_t ankiSpace = 0x2c;
constexpr uint8_t ankiAgain = 0x1e;

void turn(int step) {
    if (screen == Screen::Anki) return;
    if (screen == Screen::Countdown) {
        if (status != Status::Paused || prompt != Prompt::None) return;

        const int64_t minimum = std::min<int64_t>(remaining, 1000);
        const int64_t adjusted = constrain(remaining + int64_t(step) * minute * 1000, minimum,
                                           int64_t(maxTimerSeconds) * 1000);
        phaseLengthMs += adjusted - remaining;
        remaining = adjusted;
    } else if (screen == Screen::Settings && editing) {
        ringBrightness = constrain(ringBrightness + step * ringBrightnessStep,
                                   minRingBrightness, maxRingBrightness);
    } else if (screen == Screen::Configure && editing) {
        if (phase == Phase::Single) {
            const int increment = row == 0 ? minute : 1;
            timerSeconds = constrain(timerSeconds + step * increment, 1, maxTimerSeconds);
        } else {
            int* values[] = {&focusMinutes, &breakMinutes, &longBreakMinutes, &focusPerCycle};
            int& value = *values[row];
            value = constrain(value + step, 1, row == 3 ? maxFocusPerCycle : 99);
        }
    } else {
        int count = screen == Screen::Home ? 4 : 2;
        if (screen == Screen::Settings) count = 5;
        if (screen == Screen::Configure) count = startRow() + 1;
        row = (row + step + count) % count;
    }
    dirty = true;
}

void enterDeepSleep();

void select() {
    switch (screen) {
    case Screen::Home:
        if (row == 0) {
            enterAnki(false);
        } else if (row == 3) {
            enterDeepSleep();
        } else {
            open(row == 1 ? Screen::Timers : Screen::Settings);
        }
        break;
    case Screen::Anki:
        remote.tap(ankiSpace);
        break;
    case Screen::Timers:
        phase = row == 0 ? Phase::Focus : Phase::Single;
        open(Screen::Configure);
        break;
    case Screen::Configure:
        if (row < startRow()) {
            editing = !editing;
        } else {
            saveSettings();
            focusSession = 1;
            if (phase != Phase::Single) phase = Phase::Focus;
            startPhase();
            open(Screen::Countdown);
        }
        break;
    case Screen::Settings:
        if (row == 0) {
            soundMode = static_cast<SoundMode>((static_cast<unsigned>(soundMode) + 1) % soundOptionCount);
            settings.putUChar("soundMode", static_cast<uint8_t>(soundMode));
        } else if (row == 1) {
            ringAlert = static_cast<RingAlert>((static_cast<unsigned>(ringAlert) + 1) % ringOptionCount);
            settings.putUChar("ringAlert", static_cast<uint8_t>(ringAlert));
        } else if (row == 2) {
            countdownRing = !countdownRing;
            settings.putBool("countdownRing", countdownRing);
        } else if (row == 3) {
            if (countdownRing) {
                editing = !editing;
                if (!editing) settings.putUChar("ringBrightness", ringBrightness);
            }
        } else {
            dimAfter = (dimAfter + 1) % dimOptionCount;
            settings.putUChar("dimAfter", dimAfter);
        }
        break;
    case Screen::Countdown:
        if (status == Status::Running) {
            remaining = remainingMs(nowMs());
            status = Status::Paused;
        } else if (status == Status::Paused) {
            start();
        } else if (phase == Phase::Single) {
            startPhase();
        } else {
            prompt = Prompt::Next;
        }
        break;
    }
    dirty = true;
}

void back() {
    switch (screen) {
    case Screen::Home: break;
    case Screen::Anki:
        ankiReportStage = AnkiReportStage::Idle;
        open(ankiWithPomodoro ? Screen::Countdown : Screen::Home);
        break;
    case Screen::Settings:
        if (editing) settings.putUChar("ringBrightness", ringBrightness);
        open(Screen::Home);
        break;
    case Screen::Timers:
        open(Screen::Home);
        break;
    case Screen::Configure:
        saveSettings();
        open(Screen::Timers);
        break;
    case Screen::Countdown:
        status = Status::Ready;
        open(Screen::Configure);
        break;
    }
}

void handleButtons(bool side, bool dial) {
    const uint32_t now = millis();
    if (backPending && now - backPressedAt >= doubleClickMs) {
        backPending = false;
        if (screen == Screen::Anki) {
            remote.tap(ankiAgain);
        } else {
            prompt = Prompt::Skip;
            dirty = true;
        }
    }

    if (dialHoldPending) {
        if (side || prompt != Prompt::None) {
            dialHoldPending = false;
        } else if (!selectButton.stable) {
            dialHoldPending = false;
            select();
        } else if (selectButton.raw && now - dialHeldAt >= holdForAnkiMs) {
            enterAnki(true);
        }
    }

    if (!side && !dial) return;
    alarmActive = false;
    timerSound.stop();

    if (prompt != Prompt::None) {
        const Prompt choice = prompt;
        prompt = Prompt::None;
        if (!side) {
            if (choice == Prompt::Skip) {
                prompt = Prompt::Next;
            } else if (choice == Prompt::End || choice == Prompt::ExitAnki) {
                back();
            } else {
                advancePhase();
                startPhase();
            }
        }
        dirty = true;
        return;
    }

    if (side) {
        const bool usesDoubleClick = screen == Screen::Anki ||
            (screen == Screen::Countdown && phase != Phase::Single);
        if (!usesDoubleClick) {
            back();
        } else if (backPending) {
            backPending = false;
            prompt = screen == Screen::Anki ? Prompt::ExitAnki : Prompt::End;
            dirty = true;
        } else {
            backPending = true;
            backPressedAt = now;
        }
    } else {
        if (screen != Screen::Anki) backPending = false;
        if (screen == Screen::Countdown && phase != Phase::Single &&
            (status == Status::Running || status == Status::Paused)) {
            dialHoldPending = true;
            dialHeldAt = now;
        } else {
            select();
        }
    }
}

uint32_t dialColor(uint16_t displayColor) {
    const uint32_t red = (((displayColor >> 11) & 31) * ledLevels + 15) / 31;
    const uint32_t green = (((displayColor >> 5) & 63) * ledLevels + 31) / 63;
    const uint32_t blue = ((displayColor & 31) * ledLevels + 15) / 31;
    return (green << 16) | (red << 8) | blue;
}

uint32_t phaseDialColor() {
    if (phase == Phase::Focus) return 0x324000;      // Yellow in WS2812 GRB order.
    if (phase == Phase::ShortBreak) return 0x440400; // Green in WS2812 GRB order.
    return dialColor(phase == Phase::LongBreak ? 0x4dff : 0x77ba);
}

void setDialLights(uint32_t color, int level, int intensity = maxRingBrightness) {
    if (!dialLights) return;
    static uint32_t lastColor = 0;
    static int lastLevel = -1;
    static int lastIntensity = 0;
    if (level == lastLevel && (level == 0 || (color == lastColor && intensity == lastIntensity))) return;

    rmt_data_t pulses[dialLedCount * 24]{};
    for (int led = 0; led < dialLedCount; ++led) {
        const int brightness = constrain(level - led * ledLevels, 0, ledLevels) * intensity;
        constexpr int scale = ledLevels * maxRingBrightness;
        // Round up so the last partial LED remains visible at low brightness.
        const uint32_t red = (((color >> 8) & 255) * brightness + scale - 1) / scale;
        const uint32_t green = ((color >> 16) * brightness + scale - 1) / scale;
        const uint32_t blue = ((color & 255) * brightness + scale - 1) / scale;
        const uint32_t grb = (green << 16) | (red << 8) | blue;
        for (int bit = 0; bit < 24; ++bit) {
            const bool high = (grb >> (23 - bit)) & 1;
            auto& pulse = pulses[led * 24 + bit];
            pulse.level0 = 1;
            pulse.duration0 = high ? 8 : 4;
            pulse.duration1 = high ? 4 : 8;
        }
    }
    if (rmtWriteBlocking(dialLights, pulses, dialLedCount * 24)) {
        lastLevel = level;
        lastColor = color;
        lastIntensity = intensity;
    }
}

void enterDeepSleep() {
    if (digitalRead(wakeButtonPin) == LOW) return;
    if (rtc_gpio_pullup_en(wakeButtonPin) != ESP_OK ||
        rtc_gpio_pulldown_dis(wakeButtonPin) != ESP_OK ||
        esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON) != ESP_OK ||
        esp_sleep_enable_ext1_wakeup(1ULL << wakeButtonPin, ESP_EXT1_WAKEUP_ANY_LOW) != ESP_OK) {
        Serial.println("Could not configure the side button for deep sleep wake");
        return;
    }

    timerSound.stop();
    setDialLights(0, 0);
    display.sleep();
    digitalWrite(15, LOW);
    esp_deep_sleep_start();
}

void updateDialLights(int64_t now) {
    const int64_t elapsed = now - deadline;
    const bool flash = alarmActive && ringAlert != RingAlert::Off &&
        (ringAlert == RingAlert::UntilButton || elapsed < 5000);
    if (flash) {
        const uint32_t color = phase == Phase::Single ? dialColor(0xfe25) : phaseDialColor();
        setDialLights(color, elapsed / 250 % 2 == 0 ? fullRing : 0);
        return;
    }

    if (countdownRing && timerVisible() && phaseLengthMs > 0 &&
        (status == Status::Running || status == Status::Paused)) {
        const int level = (remainingMs(now) * fullRing + phaseLengthMs - 1) / phaseLengthMs;
        setDialLights(phaseDialColor(), std::min(int(fullRing), level), ringBrightness);
        return;
    }
    setDialLights(0, 0);
}

int item(int index, const char* label, const char* value = "", int top = 0, bool enabled = true) {
    const bool compact = screen == Screen::Settings;
    const int y = 40 + (compact ? 26 : 35) * (index - top);
    const int height = compact ? 24 : 30;
    const bool selected = row == index;
    const bool startAction = screen == Screen::Configure && index == startRow();
    const uint16_t fill = selected && enabled ? ui::selected : ui::surface;
    const uint16_t outline = selected && enabled ? ui::accent : ui::border;
    ui::frame(display, ui::left, y, ui::contentWidth, height, 6, fill, outline);

    if (startAction) {
        ui::centerText(display, 160, y + 5, label, selected ? ui::accent : ui::ink, fonts::label);
    } else {
        const uint16_t color = enabled ? ui::ink : ui::disabled;
        const auto& face = compact ? fonts::small : fonts::body;
        const int labelY = y + (compact ? 4 : 5);
        display.text(23, labelY, label, color, face);
        const bool adjusting = selected && enabled && editing;
        if (adjusting) {
            const int textWidth = Display::textWidth(value, face);
            display.roundRect(290 - textWidth, y + 4, textWidth + 12, height - 8, 5, ui::accent);
        }
        const uint16_t valueColor = !enabled ? ui::disabled : adjusting ? ui::background :
                                    selected ? ui::accent : ui::muted;
        ui::rightText(display, 296, labelY, value, valueColor, face);
    }
    return y;
}

void brightnessItem(int top) {
    char value[8];
    snprintf(value, sizeof(value), "%d%%", ringBrightness);
    const int y = item(3, "Ring brightness", value, top, countdownRing);
    constexpr int x = 144;
    constexpr int width = 101;
    constexpr int handleWidth = 8;
    const int offset = (ringBrightness - minRingBrightness) * (width - handleWidth) /
                       (maxRingBrightness - minRingBrightness);
    const uint16_t marker = countdownRing ? ui::accent : ui::disabled;
    display.roundRect(x, y + 10, width, 4, 2, ui::border);
    display.roundRect(x, y + 10, offset + handleWidth / 2, 4, 2, marker);
    display.roundRect(x + offset, y + 8, handleWidth, 8, 4, marker);
}

void drawBattery() {
    const int charge = battery.percent();
    const bool charging = battery.isCharging();
    const uint16_t iconColor = charging ? ui::accent : charge >= 0 && charge <= 20 ? ui::amber : ui::muted;
    constexpr int iconX = 243;
    constexpr int iconY = 14;
    ui::frame(display, 238, 7, 70, 24, 7, ui::surface, ui::border);
    ui::frame(display, iconX, iconY, 19, 11, 2, ui::surface, iconColor);
    display.rect(iconX + 19, iconY + 3, 2, 5, iconColor);

    if (charging) {
        constexpr uint8_t bolt[] = {0x06, 0x0e, 0x1c, 0x3e, 0x0e, 0x0c, 0x18};
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 6; ++col) {
                if (bolt[row] & (0x20 >> col)) {
                    display.rect(iconX + 6 + col, iconY + 2 + row, 1, 1, iconColor);
                }
            }
        }
    } else if (charge > 0) {
        const int fill = (charge * 15 + 99) / 100;
        display.rect(iconX + 2, iconY + 2, fill, 7, iconColor);
    }

    char label[8] = "--%";
    if (charge >= 0) snprintf(label, sizeof(label), "%d%%", charge);
    ui::rightText(display, 301, 11, label, charge < 0 ? ui::muted : ui::ink, fonts::small);
}

void drawAnkiTimer() {
    const uint16_t color = phaseColor(phase);
    char label[24];
    const char* name = phaseName(phase);
    if (phase == Phase::LongBreak) {
        snprintf(label, sizeof(label), "%s", name);
    } else {
        snprintf(label, sizeof(label), "%s #%d", name, focusSession);
    }

    char time[24];
    const int seconds = secondsLeft();
    if (status == Status::Finished) {
        snprintf(time, sizeof(time), "Complete");
    } else {
        snprintf(time, sizeof(time), "%s%02d:%02d", status == Status::Paused ? "Paused " : "",
                 seconds / minute, seconds % minute);
    }

    ui::frame(display, ui::left, 41, ui::contentWidth, 26, 6, ui::surface, ui::border);
    display.roundRect(21, 50, 7, 7, 3, color);
    display.text(36, 45, label, ui::ink, fonts::body);
    ui::rightText(display, 296, 45, time, color, fonts::label);
}

void drawAnkiControls() {
    const bool ready = remote.readyForKeys();
    const char* state = ready ? "Keyboard ready" :
                        remote.connected() ? "Waiting for Mac keyboard setup" :
                        ankiReady ? "Pair with T-Embed Anki" : "Bluetooth startup failed";
    const int statusY = ankiWithPomodoro ? 71 : 46;
    display.roundRect(13, statusY + 4, 6, 6, 3, ready ? ui::accent : ui::amber);
    display.text(25, statusY, state, ready ? ui::accent : ui::amber, fonts::small);

    const int controlsY = ankiWithPomodoro ? 91 : 72;
    const int height = ankiWithPomodoro ? 50 : 60;
    ui::frame(display, 12, controlsY, 190, height, 8, ui::selected, ui::border);
    ui::frame(display, 210, controlsY, 98, height, 8, ui::surface, ui::border);
    const int controlsCenter = controlsY + height / 2;
    display.text(25, controlsCenter - 17, "Dial press", ui::accent, fonts::small);
    display.text(25, controlsCenter + 1, "Show answer / Good", ui::ink, fonts::body);
    display.text(223, controlsCenter - 17, "Side press", ui::muted, fonts::small);
    display.text(223, controlsCenter + 1, "Again", ui::ink, fonts::label);
}

void drawPrompt() {
    char question[40];
    const char* action = "Dial: confirm";
    const char* detail = "";
    switch (prompt) {
    case Prompt::None: return;
    case Prompt::Next: {
        const Phase next = nextPhase();
        const char* name = next == Phase::Focus ? "focus session" :
                           next == Phase::ShortBreak ? "short break" : "long break";
        snprintf(question, sizeof(question), "Go to %s?", name);
        action = "Dial: start";
        if (status == Status::Finished) detail = "Current phase complete";
        break;
    }
    case Prompt::Skip:
        snprintf(question, sizeof(question), "Skip this phase?");
        action = "Dial: skip";
        detail = "Choose when to start the next phase.";
        break;
    case Prompt::End:
        snprintf(question, sizeof(question), "End this Pomodoro?");
        action = "Dial: end";
        detail = "This ends the current cycle.";
        break;
    case Prompt::ExitAnki:
        snprintf(question, sizeof(question), "%s", ankiWithPomodoro ? "Return to Pomodoro?" : "Leave Anki Remote?");
        action = ankiWithPomodoro ? "Dial: return" : "Dial: leave";
        if (ankiWithPomodoro && status == Status::Running) detail = "Your timer will keep running.";
        break;
    }
    display.shadeBody(36);
    ui::frame(display, 21, 44, 278, 101, 10, ui::surface, ui::border);
    const auto& titleFace = Display::textWidth(question, fonts::heading) <= 250 ? fonts::heading : fonts::label;
    ui::centerText(display, 160, *detail ? 52 : 64, question, ui::ink, titleFace);
    if (*detail) ui::centerText(display, 160, 81, detail, ui::muted, fonts::small);
    ui::button(display, 33, 104, 123, "Side: cancel", false);
    ui::button(display, 164, 104, 123, action, true);
}

void render() {
    display.rect(0, 0, Display::width, Display::height, ui::background);
    const char* title = "";
    uint16_t titleColor = ui::ink;
    char numberedTitle[24];
    const char* help = "Turn to select  /  Press to open";
    char value[32];
    char diagnostic[37];

    switch (screen) {
    case Screen::Home:
        title = "Study";
        ui::tile(display, 12, 42, 144, 46, ui::Icon::Cards, "Anki", row == 0);
        ui::tile(display, 164, 42, 144, 46, ui::Icon::Timer, "Timers", row == 1);
        ui::tile(display, 12, 95, 144, 46, ui::Icon::Settings, "Settings", row == 2);
        ui::tile(display, 164, 95, 144, 46, ui::Icon::Sleep, "Sleep", row == 3);
        if (row == 3) {
            help = "Press to sleep  /  Side button wakes";
        } else if (esp_reset_reason() == ESP_RST_PANIC && previousAnkiStage != AnkiReportStage::Idle) {
            snprintf(diagnostic, sizeof(diagnostic), "Boot %d / Anki: %s",
                     int(esp_reset_reason()), reportStageName(previousAnkiStage));
            help = diagnostic;
        }
        break;
    case Screen::Settings: {
        title = "Settings";
        const int top = row == 4 ? 1 : 0;
        if (top == 0) item(0, "Timer sound", soundOptions[static_cast<unsigned>(soundMode)]);
        item(1, "Finish lights", ringOptions[static_cast<unsigned>(ringAlert)], top);
        item(2, "Countdown ring", countdownRing ? "On" : "Off", top);
        brightnessItem(top);
        if (top > 0) item(4, "Dim screen after", dimOptions[dimAfter].label, top);
        ui::scrollbar(display, 40, 102, top, 4, 5);
        help = editing ? "Turn to adjust  /  Press to save" :
               row == 3 && !countdownRing ? "Turn on Countdown ring to adjust brightness" :
               "Turn to scroll  /  Press to change  /  Side back";
        break;
    }
    case Screen::Anki:
        title = "Anki Remote";
        if (ankiWithPomodoro) drawAnkiTimer();
        drawAnkiControls();
        help = ankiWithPomodoro ? "Double-press side to return to Pomodoro" : "Double-press side to exit";
        break;
    case Screen::Timers:
        title = "Timers";
        snprintf(value, sizeof(value), "%dm focus  /  %dm short break", focusMinutes, breakMinutes);
        ui::tile(display, 12, 42, 296, 46, ui::Icon::Focus, "Pomodoro", row == 0, value);
        snprintf(value, sizeof(value), "%02d:%02d", timerSeconds / minute, timerSeconds % minute);
        ui::tile(display, 12, 95, 296, 46, ui::Icon::Timer, "Countdown", row == 1, value);
        help = "Press to set up  /  Side to go back";
        break;
    case Screen::Configure:
        title = phase == Phase::Single ? "Countdown setup" : "Pomodoro setup";
        if (phase == Phase::Single) {
            snprintf(value, sizeof(value), "%02d", timerSeconds / minute);
            item(0, "Minutes", value);
            snprintf(value, sizeof(value), "%02d", timerSeconds % minute);
            item(1, "Seconds", value);
            item(2, "Start countdown");
        } else {
            const char* labels[] = {"Focus duration", "Short break duration", "Long break duration",
                                    "Focus per long break", "Start Pomodoro"};
            const int values[] = {focusMinutes, breakMinutes, longBreakMinutes, focusPerCycle};
            const int top = constrain(row - 1, 0, 2);
            for (int index = top; index < top + 3; ++index) {
                if (index == startRow()) {
                    item(index, labels[index], "", top);
                } else {
                    snprintf(value, sizeof(value), index == 3 ? "%d sessions" : "%d min", values[index]);
                    item(index, labels[index], value, top);
                }
            }
            ui::scrollbar(display, 40, 100, top, 3, 5);
        }
        help = editing ? "Turn to adjust  /  Press to save" : "Turn to scroll  /  Press to select";
        break;
    case Screen::Countdown: {
        title = phaseName(phase);
        if (phase != Phase::Single) titleColor = phaseColor(phase);
        if (phase == Phase::Focus || phase == Phase::ShortBreak) {
            snprintf(numberedTitle, sizeof(numberedTitle), "%s #%d",
                     phase == Phase::Focus ? "Focus session" : "Short break", focusSession);
            title = numberedTitle;
        }
        const int seconds = secondsLeft();
        snprintf(value, sizeof(value), "%02d:%02d", seconds / minute, seconds % minute);
        const auto color = phase == Phase::Single && status != Status::Running
            ? ui::amber : phaseColor(phase);
        ui::centerText(display, 160, 36, value, color, fonts::clock);
        const char* caption = status == Status::Paused ? "Paused" : "Running";
        if (status == Status::Finished) caption = phase == Phase::Single ? "Time is up" : "Complete";
        if (phase == Phase::Single) {
            display.text(ui::left, 113, caption, color, fonts::small);
            display.roundRect(ui::left, 132, ui::contentWidth, 7, 2, ui::border);
            if (phaseLengthMs > 0 && seconds > 0) {
                const int fill = std::min(ui::contentWidth, int(remainingMs(nowMs()) * ui::contentWidth / phaseLengthMs));
                if (fill > 0) display.roundRect(ui::left, 132, fill, 7, 2, color);
            }
            help = status == Status::Running ? "Press to pause  /  Side to reset" :
                   status == Status::Paused ? "Turn +/-1m  /  Press resume  /  Side reset" :
                                              "Press to restart  /  Side to reset";
        } else {
            snprintf(value, sizeof(value), "%d/%d  %s", focusSession, focusPerCycle, caption);
            display.text(ui::left, 113, value, color, fonts::small);
            ui::rightText(display, ui::right, 113, "Side skips  /  Double side ends", ui::muted, fonts::small);
            drawCycleProgress();
            help = status == Status::Running ? "Press to pause  /  Hold to open Anki" :
                   status == Status::Paused ? "Turn +/-1m  /  Press resume  /  Hold for Anki" :
                                              "Press for the next phase";
        }
        break;
    }
    }

    const bool largeTitle = Display::textWidth(title, fonts::heading) <= 220;
    display.text(ui::left, largeTitle ? 6 : 10, title, titleColor,
                 largeTitle ? fonts::heading : fonts::label);
    drawBattery();
    display.rect(ui::left, 35, ui::contentWidth, 1, ui::border);
    if (prompt == Prompt::None) ui::footer(display, help);
    else drawPrompt();
    display.present();
}

}

namespace {
const char* reportStageName(AnkiReportStage stage) {
    switch (stage) {
    case AnkiReportStage::Idle: return "idle";
    case AnkiReportStage::RemoteOpen: return "remote open";
    case AnkiReportStage::Press: return "sending press";
    case AnkiReportStage::PressQueued: return "press queued";
    case AnkiReportStage::Release: return "sending release";
    case AnkiReportStage::ReleaseQueued: return "release queued";
    }
    return "unavailable";
}
}

void setup() {
    Serial.begin(115200);
    if (ankiTraceMagic == traceMagic) previousAnkiStage = ankiReportStage;
    ankiTraceMagic = traceMagic;
    ankiReportStage = AnkiReportStage::Idle;
    pinMode(4, INPUT_PULLUP);
    pinMode(5, INPUT_PULLUP);
    dialPosition = dialPins();
    attachInterrupt(4, readDial, CHANGE);
    attachInterrupt(5, readDial, CHANGE);
    pinMode(0, INPUT_PULLUP);
    if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1) rtc_gpio_deinit(wakeButtonPin);
    pinMode(wakeButtonPin, INPUT_PULLUP);
    display.begin();
    battery.begin();
    Serial.println("Study firmware: display initialized");
    dialLights = rmtInit(14, RMT_TX_MODE, RMT_MEM_64);
    if (dialLights) rmtSetTick(dialLights, 100);
    setDialLights(0, 0);
    settings.begin("study");
    const uint8_t savedDimAfter = settings.getUChar("dimAfter", defaultDimOption);
    dimAfter = savedDimAfter < dimOptionCount ? savedDimAfter : defaultDimOption;
    const uint8_t previousSound = settings.getBool("timerSound", false) ? 1 : 0;
    const uint8_t savedSoundMode = settings.getUChar("soundMode", previousSound);
    if (savedSoundMode < soundOptionCount) soundMode = static_cast<SoundMode>(savedSoundMode);
    countdownRing = settings.getBool("countdownRing", false);
    ringBrightness = constrain(int(settings.getUChar("ringBrightness", maxRingBrightness)),
                               minRingBrightness, maxRingBrightness);
    const uint8_t savedRingAlert = settings.getUChar("ringAlert", 0);
    if (savedRingAlert < ringOptionCount) ringAlert = static_cast<RingAlert>(savedRingAlert);
    focusMinutes = constrain(settings.getUInt("focus", 25), 1U, 99U);
    breakMinutes = constrain(settings.getUInt("break", 5), 1U, 99U);
    longBreakMinutes = constrain(settings.getUInt("longBreak", 15), 1U, 99U);
    focusPerCycle = constrain(settings.getUInt("focusCount", 4), 1U, unsigned(maxFocusPerCycle));
    timerSeconds = constrain(settings.getUInt("timer", 300), 1U, unsigned(maxTimerSeconds));
    backButton.raw = backButton.stable = digitalRead(wakeButtonPin) == LOW;
    lastActivity = millis();
}

void loop() {
    const int64_t now = nowMs();
    // Give timer completion priority over a button that could otherwise send a key.
    if (status == Status::Running && now >= deadline) {
        remaining = 0;
        status = Status::Finished;
        dialHoldPending = false;
        lastActivity = millis();
        alarmActive = true;
        nextChimeAt = now + repeatChimeMs;
        if (soundMode != SoundMode::Off) timerSound.start();
        if (ankiWithPomodoro) {
            backPending = false;
            prompt = Prompt::Next;
        } else if (phase != Phase::Single && prompt == Prompt::None && !backPending) {
            prompt = Prompt::Next;
        }
        dirty = true;
    }

    const int steps = dialSteps.exchange(0, std::memory_order_relaxed);
    const bool side = backButton.pressed();
    const bool dial = selectButton.pressed();
    const bool activity = steps != 0 || side || dial;
    if (activity) lastActivity = millis();
    if (!activity || !screenDimmed) {
        for (int step = 0; step < abs(steps); ++step) turn(steps > 0 ? 1 : -1);
        handleButtons(side, dial);
    }

    timerSound.update();
    if (alarmActive && soundMode == SoundMode::UntilButton && now >= nextChimeAt) {
        timerSound.start();
        nextChimeAt = now + repeatChimeMs;
    }
    updateDialLights(now);
    if (timerVisible() && secondsLeft() != lastSeconds) {
        lastSeconds = secondsLeft();
        dirty = true;
    }
    static bool priorLink = false;
    const bool link = remote.connected();
    static bool priorKeyboard = false;
    const bool keyboard = remote.readyForKeys();
    if (screen == Screen::Anki && (link != priorLink || keyboard != priorKeyboard)) dirty = true;
    priorLink = link;
    priorKeyboard = keyboard;

    if (battery.update()) dirty = true;
    if (dirty) {
        render();
        dirty = false;
    }
    const uint32_t idleTimeout = dimOptions[dimAfter].timeoutMs;
    screenDimmed = idleTimeout != 0 && millis() - lastActivity >= idleTimeout;
    display.setBacklight(screenDimmed ? Display::Backlight::Dim : Display::Backlight::Full);

    static uint32_t lastReport = 0;
    if (millis() - lastReport >= 3000 && millis() < 30000) {
        Serial.printf("Study startup: reset reason %d; previous Anki report: %s\n",
                      int(esp_reset_reason()), reportStageName(previousAnkiStage));
        lastReport = millis();
    }
    delay(1);
}
