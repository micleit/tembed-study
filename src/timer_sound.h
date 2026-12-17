#pragma once

#include <Arduino.h>
#include <cmath>
#include <driver/i2s.h>

class TimerSound {
public:
    void start() {
        if (playing) return;
        i2s_config_t config{};
        config.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
        config.sample_rate = sampleRate;
        config.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
        config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
        config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
        config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
        config.dma_buf_count = dmaBuffers;
        config.dma_buf_len = chunkFrames;
        config.tx_desc_auto_clear = true;

        i2s_pin_config_t pins{};
        pins.mck_io_num = I2S_PIN_NO_CHANGE;
        pins.bck_io_num = 46;
        pins.ws_io_num = 40;
        pins.data_out_num = 7;
        pins.data_in_num = I2S_PIN_NO_CHANGE;

        esp_err_t result = i2s_driver_install(port, &config, 0, nullptr);
        if (result == ESP_OK) {
            playing = true;
            result = i2s_set_pin(port, &pins);
        }
        if (result != ESP_OK) {
            stop();
            Serial.printf("Timer speaker: %s\n", esp_err_to_name(result));
            return;
        }
        i2s_zero_dma_buffer(port);
        frame = 0;
    }

    void update() {
        if (!playing) return;
        if (frame == totalFrames) {
            if (millis() - queuedAt >= drainMs) stop();
            return;
        }

        int16_t samples[chunkFrames][2];
        const int count = std::min(int(chunkFrames), totalFrames - frame);
        for (int i = 0; i < count; ++i) {
            const int16_t value = sample(frame + i);
            samples[i][0] = value;
            samples[i][1] = value;
        }

        size_t written = 0;
        const esp_err_t result = i2s_write(port, samples, count * sizeof(samples[0]), &written, 0);
        if (result != ESP_OK && result != ESP_ERR_TIMEOUT) {
            stop();
            Serial.printf("Timer speaker: %s\n", esp_err_to_name(result));
            return;
        }
        frame += written / sizeof(samples[0]);
        if (frame == totalFrames) queuedAt = millis();
    }

    void stop() {
        if (!playing) return;
        i2s_driver_uninstall(port);
        playing = false;
    }

private:
    static constexpr i2s_port_t port = I2S_NUM_1;
    static constexpr int sampleRate = 16000;
    static constexpr int dmaBuffers = 6;
    static constexpr int chunkFrames = 128;
    static constexpr int drainMs = 1000 * dmaBuffers * chunkFrames / sampleRate + 10;
    static constexpr int noteFrames = sampleRate / 10;
    static constexpr int gapFrames = sampleRate / 25;
    static constexpr int totalFrames = 2 * noteFrames + gapFrames;
    bool playing = false;
    int frame = 0;
    uint32_t queuedAt = 0;

    static int16_t sample(int index) {
        if (index >= noteFrames && index < noteFrames + gapFrames) return 0;
        const bool highNote = index >= noteFrames + gapFrames;
        const int position = highNote ? index - noteFrames - gapFrames : index;
        constexpr int rampFrames = sampleRate / 100;
        const int envelope = std::min(rampFrames, std::min(position, noteFrames - 1 - position));
        const float frequency = highNote ? 1320.0f : 880.0f;
        const float angle = 6.2831853f * frequency * position / sampleRate;
        return static_cast<int16_t>(6500.0f * envelope / rampFrames * sinf(angle));
    }
};
