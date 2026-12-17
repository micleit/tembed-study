#pragma once

#include <Arduino.h>
#include <Wire.h>

class BatteryGauge {
public:
    void begin() {
        available = Wire.begin(8, 18, 100000);
        if (available) Wire.setTimeOut(20);
        lastPoll = millis() - pollInterval;
    }

    int percent() const { return charge; }
    bool isCharging() const { return charging; }

    // Report a change only when the header needs to be redrawn.
    bool update() {
        const uint32_t now = millis();
        if (!available || now - lastPoll < pollInterval) return false;
        lastPoll = now;

        int reading = readCharge();
        if (reading >= 0) {
            lastGood = now;
        } else if (charge >= 0 && now - lastGood < staleInterval) {
            reading = charge;
        }

        const bool chargingNow = readCharging();
        const bool changed = reading != charge || chargingNow != charging;
        charge = reading;
        charging = chargingNow;
        return changed;
    }

private:
    static constexpr uint8_t gaugeAddress = 0x55;
    static constexpr uint8_t stateOfCharge = 0x2c;
    static constexpr uint8_t chargerAddress = 0x6b;
    static constexpr uint8_t chargerStatus = 0x0b;
    static constexpr uint32_t pollInterval = 5000;
    static constexpr uint32_t staleInterval = 15000;
    bool available = false;
    bool charging = false;
    int charge = -1;
    uint32_t lastPoll = 0;
    uint32_t lastGood = 0;

    static bool readRegister(uint8_t address, uint8_t reg, size_t bytes) {
        Wire.beginTransmission(address);
        Wire.write(reg);
        return Wire.endTransmission(false) == 0 && Wire.requestFrom(address, bytes, true) == bytes;
    }

    static int readCharge() {
        if (!readRegister(gaugeAddress, stateOfCharge, 2)) return -1;

        // StateOfCharge is an unsigned little-endian word in percent.
        const int low = Wire.read();
        const int high = Wire.read();
        return high == 0 && low >= 0 && low <= 100 ? low : -1;
    }

    static bool readCharging() {
        if (!readRegister(chargerAddress, chargerStatus, 1)) return false;
        const int status = Wire.read();
        if (status < 0) return false;
        // BQ25896 CHRG_STAT bits identify pre-charge and fast charge.
        const int chargeState = (status >> 3) & 3;
        return chargeState == 1 || chargeState == 2;
    }
};
