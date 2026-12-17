#pragma once

#include <atomic>
#include <BLEDevice.h>
#include <BLE2902.h>
#include <BLEHIDDevice.h>
#include <BLESecurity.h>
#include <esp_bt_main.h>

enum class AnkiReportStage : uint32_t {
    Idle, RemoteOpen, Press, PressQueued, Release, ReleaseQueued
};

extern volatile AnkiReportStage ankiReportStage;

class Remote : public BLEServerCallbacks {
public:
    bool begin() {
        if (server) return true;
        BLEDevice::init("T-Embed Anki");
        if (esp_bluedroid_get_status() != ESP_BLUEDROID_STATUS_ENABLED) {
            Serial.println("Anki remote: Bluetooth initialization failed");
            return false;
        }
        server = BLEDevice::createServer();
        server->setCallbacks(this);
        auto* hid = new BLEHIDDevice(server);
        // The Arduino BLE callback dispatches report completions to every
        // registered service. Unstarted characteristics have no parent pointer.
        server->removeService(hid->batteryService());
        keys = hid->inputReport(1);
        auto* output = hid->outputReport(1);
        uint8_t idleLeds = 0;
        output->setValue(&idleLeds, 1);
        inputSubscription = static_cast<BLE2902*>(keys->getDescriptorByUUID(BLEUUID(uint16_t(0x2902))));
        inputSubscription->setCallbacks(&subscriptionCallbacks);
        uint8_t idleReport[8]{};
        keys->setValue(idleReport, sizeof(idleReport));
        hid->manufacturer()->setValue("T-Embed Study");
        // PnP ID fields are little-endian. Source 1 identifies the Bluetooth SIG namespace.
        uint8_t pnpId[] = {0x01, 0xe5, 0x02, 0x01, 0x00, 0x01, 0x00};
        hid->deviceInfo()->getCharacteristic(BLEUUID(uint16_t(0x2a50)))->setValue(pnpId, sizeof(pnpId));
        hid->hidInfo(0, 2);
        static uint8_t keyboardMap[] = {
            0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01,
            0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01,
            0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
            0x75, 0x08, 0x95, 0x01, 0x81, 0x01,
            0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x75, 0x01, 0x95, 0x05, 0x91, 0x02,
            0x75, 0x03, 0x95, 0x01, 0x91, 0x01,
            0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x15, 0x00, 0x25, 0x65,
            0x75, 0x08, 0x95, 0x06, 0x81, 0x00, 0xc0
        };
        auto* security = new BLESecurity();
        security->setAuthenticationMode(ESP_LE_AUTH_BOND);
        security->setCapability(ESP_IO_CAP_NONE);
        security->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
        security->setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
        BLEDevice::setEncryptionLevel(ESP_BLE_SEC_ENCRYPT_NO_MITM);
        BLEDevice::setCustomGattsHandler(handleGattEvent);
        BLEDevice::setCustomGapHandler([](esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t* data) {
            if (event == ESP_GAP_BLE_AUTH_CMPL_EVT) {
                const auto& auth = data->ble_security.auth_cmpl;
                Serial.printf("Anki pairing: success=%d status=0x%02x\n", auth.success, auth.fail_reason);
            }
        });
        hid->reportMap(keyboardMap, sizeof(keyboardMap));
        hid->deviceInfo()->start();
        hid->hidService()->start();
        auto* advertising = server->getAdvertising();
        BLEAdvertisementData payload;
        payload.setFlags(ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT);
        payload.setAppearance(HID_KEYBOARD);
        payload.setCompleteServices(BLEUUID(uint16_t(0x1812)));
        payload.setName("T-Embed Anki");
        advertising->setAdvertisementData(payload);
        advertising->start();
        return true;
    }

    bool connected() const { return link.load() != noLink; }
    bool readyForKeys() const { return connected() && subscribed.load(); }

    void tap(uint8_t code) {
        const uint32_t connection = link.load();
        if (connection == noLink || !subscribed.load()) return;
        uint8_t report[8] = {0, 0, code};
        ankiReportStage = AnkiReportStage::Press;
        if (!notify(connection, report)) {
            ankiReportStage = AnkiReportStage::RemoteOpen;
            return;
        }
        ankiReportStage = AnkiReportStage::PressQueued;
        delay(25);
        if (link.load() != connection) return;
        report[2] = 0;
        ankiReportStage = AnkiReportStage::Release;
        notify(connection, report);
        ankiReportStage = AnkiReportStage::ReleaseQueued;
    }

private:
    static constexpr uint32_t noLink = UINT32_MAX;
    static std::atomic<uint32_t> link;
    class SubscriptionCallbacks : public BLEDescriptorCallbacks {
    public:
        explicit SubscriptionCallbacks(std::atomic<bool>& enabled) : enabled(enabled) {}
        void onWrite(BLEDescriptor* descriptor) override {
            enabled.store(static_cast<BLE2902*>(descriptor)->getNotifications());
        }
    private:
        std::atomic<bool>& enabled;
    };

    std::atomic<bool> subscribed{false};
    SubscriptionCallbacks subscriptionCallbacks{subscribed};
    BLE2902* inputSubscription = nullptr;
    BLEServer* server = nullptr;
    BLECharacteristic* keys = nullptr;

    bool notify(uint32_t connection, uint8_t (&report)[8]) {
        // Use the GATT connection directly so report transmission does not walk
        // Arduino BLE's peer map while the Bluetooth task can modify it.
        const auto iface = static_cast<esp_gatt_if_t>(connection >> 16);
        const auto id = static_cast<uint16_t>(connection);
        const auto result = esp_ble_gatts_send_indicate(iface, id, keys->getHandle(),
                                                        sizeof(report), report, false);
        if (result != ESP_OK) Serial.printf("Anki report failed: %s\n", esp_err_to_name(result));
        return result == ESP_OK;
    }

    static void handleGattEvent(esp_gatts_cb_event_t event, esp_gatt_if_t iface,
                                esp_ble_gatts_cb_param_t* data) {
        if (event == ESP_GATTS_CONNECT_EVT && iface != ESP_GATT_IF_NONE) {
            link.store((uint32_t(iface) << 16) | data->connect.conn_id);
        }
    }

    void onDisconnect(BLEServer* disconnectedServer) override {
        link.store(noLink);
        subscribed.store(false);
        disconnectedServer->startAdvertising();
    }
};
