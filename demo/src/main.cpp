#include <Arduino.h>
#include <BLE2902.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <Wire.h>
#include <esp_mac.h>
#include <MPU6050.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "board.h"
#include "ntc_sensor.h"
#include "telemetry_packet.h"

namespace {

constexpr char kDeviceName[] = "ESP32-IMU";
constexpr char kServiceUuid[] = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
constexpr char kRxUuid[] = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
constexpr char kTxUuid[] = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";

constexpr uint32_t kSamplePeriodUs = 40000;  // 25 Hz
constexpr uint32_t kIdleFlushMs = 1000;
constexpr uint32_t kNtcPeriodMs = 250;  // 4 Hz; the read itself averages 128 ms

constexpr uint16_t kPredBlinkOnMs = 60;
constexpr uint16_t kPredBlinkOffMs = 60;
constexpr uint16_t kBeaconOnMs = 100;
constexpr uint16_t kBeaconOffMs = 150;
constexpr uint32_t kBeaconGapMs = 1000;
constexpr uint32_t kBeaconWindowMs = 60000;
constexpr uint8_t kBeaconMaxFlashes = 10;

constexpr uint16_t kHeartbeatMs = 100;
constexpr uint32_t kHeartbeatCycleMs = 2000;
constexpr uint16_t kErrorBlinkOnMs = 80;
constexpr uint16_t kErrorBlinkOffMs = 80;
constexpr uint8_t kErrorBlinks = 5;
constexpr uint32_t kErrorCycleMs = 3000;

constexpr uint8_t kCommandNone = 0;
constexpr uint8_t kCommandBeacon = 1;
constexpr uint8_t kCommandPred = 2;
constexpr uint8_t kCommandTimeSync = 3;

constexpr uint8_t kResultOk = 0;
constexpr uint8_t kResultRejected = 1;

void ledWrite(bool on) {
    // The Zero has a single onboard WS2812; use green for every on-state.
    rgbLedWrite(kLedPin, 0, on ? 64 : 0, 0);
}

MPU6050 mpu;
NtcSensor ntc;

BLEServer *bleServer = nullptr;
BLECharacteristic *txChar = nullptr;
volatile bool deviceConnected = false;
volatile bool restartAdvertising = false;
volatile bool statusDirty = true;

uint8_t deviceId[6] = {0};

uint8_t frameBuffer[telemetry::kImuFrameSize];
uint8_t chunkBuffer[telemetry::kImuFrameSize + 1];

telemetry::ImuSample rows[telemetry::kImuMaxRows];
uint8_t rowCount = 0;
uint16_t nextTick = 0;
uint32_t lastSampleMs = 0;

uint16_t imuSequence = 0;
uint16_t temperatureSequence = 0;
uint16_t statusSequence = 0;
uint32_t lastTemperatureVersion = 0;
uint32_t lastStatusMs = 0;
uint32_t nextSampleUs = 0;

bool mpuReady = false;
bool ntcReady = false;
uint32_t mpuRetryAt = 0;

/* LED state, only touched from loop(). */
uint8_t predBlinksRemaining = 0;
bool predBlinkOn = false;
uint32_t predBlinkNextMs = 0;

bool campaignActive = false;
uint32_t campaignEndMs = 0;
uint8_t beaconFlashes = 0;
uint8_t beaconRemaining = 0;
bool beaconOn = false;
uint32_t beaconNextMs = 0;
uint32_t nextBurstMs = 0;

uint32_t bgCycleStart = 0;
uint8_t bgBlinksDone = 0;
bool bgBlinkOn = false;
uint32_t bgBlinkNextMs = 0;

uint8_t lastCommand = kCommandNone;
uint8_t lastResult = kResultOk;

char rxLine[64];
size_t rxLen = 0;

char serialLine[64];
size_t serialLen = 0;

int64_t timeOffsetMs = 0;
bool timeValid = false;

portMUX_TYPE g_commandMux = portMUX_INITIALIZER_UNLOCKED;
char g_pendingCommand[64];
volatile bool g_commandPending = false;

struct TemperatureReading {
    float ambient_c;
    bool valid;
    uint32_t at_ms;
    uint32_t version;
};

TemperatureReading g_temperature{0.0f, false, 0, 0};
portMUX_TYPE g_temperatureMux = portMUX_INITIALIZER_UNLOCKED;

uint8_t blinksForLabel(const char *label) {
    // The dashboard predicts standing/walking/running; "still" stays for
    // compatibility with the legacy estimator labels.
    if (!strcasecmp(label, "standing") || !strcasecmp(label, "still")) return 1;
    if (!strcasecmp(label, "walking")) return 3;
    if (!strcasecmp(label, "running")) return 4;
    return 5;
}

void handleCommand(const char *line) {
    taskENTER_CRITICAL(&g_commandMux);
    strncpy(g_pendingCommand, line, sizeof(g_pendingCommand) - 1);
    g_pendingCommand[sizeof(g_pendingCommand) - 1] = '\0';
    g_commandPending = true;
    taskEXIT_CRITICAL(&g_commandMux);
}

class ServerCallbacks : public BLEServerCallbacks {
#if defined(CONFIG_BLUEDROID_ENABLED)
    void onConnect(BLEServer *server, esp_ble_gatts_cb_param_t *param) override {
        deviceConnected = true;
        statusDirty = true;
        Serial.println("[BLE] connected");
        // 15 ms minimum, 30 ms maximum, no latency, 4 s supervision timeout.
        server->requestConnParams(param->connect.remote_bda, 12, 24, 0, 400);
    }
#elif defined(CONFIG_NIMBLE_ENABLED)
    void onConnect(BLEServer *server, ble_gap_conn_desc *desc) override {
        deviceConnected = true;
        statusDirty = true;
        Serial.println("[BLE] connected");
        server->requestConnParams(desc->conn_handle, 12, 24, 0, 400);
    }
#endif
    void onDisconnect(BLEServer *) override {
        deviceConnected = false;
        restartAdvertising = true;
        statusDirty = true;
        Serial.println("[BLE] disconnected");
    }
};

class RxCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic *characteristic) override {
        String value = characteristic->getValue();
        for (size_t index = 0; index < value.length(); ++index) {
            const char ch = value[index];
            if (ch == '\n' || ch == '\r') {
                if (rxLen > 0) {
                    rxLine[rxLen] = '\0';
                    handleCommand(rxLine);
                    rxLen = 0;
                }
            } else if (rxLen < sizeof(rxLine) - 1) {
                rxLine[rxLen++] = ch;
            }
        }
    }
};

bool mpuSampleNonZero() {
    int16_t ax, ay, az, gx, gy, gz;
    mpu.getMotion6(&ax, &ay, &az, &gx, &gy, &gz);
    return ax != 0 || ay != 0 || az != 0 || gx != 0 || gy != 0 || gz != 0;
}

bool initMpu() {
    if (!mpu.testConnection()) {
        return false;
    }
    mpu.initialize();
    for (uint8_t attempt = 0; attempt < 5; ++attempt) {
        mpu.reset();
        delay(150);
        mpu.setSleepEnabled(false);
        mpu.setClockSource(MPU6050_CLOCK_PLL_XGYRO);
        mpu.setRate(9);  // 1 kHz / (1 + 9) = 100 Hz internal
        mpu.setDLPFMode(MPU6050_DLPF_BW_20);
        mpu.setFullScaleAccelRange(MPU6050_ACCEL_FS_2);
        mpu.setFullScaleGyroRange(MPU6050_GYRO_FS_250);
        delay(100);
        if (mpuSampleNonZero()) {
            return true;
        }
    }
    return false;
}

void setupBle() {
    BLEDevice::init(kDeviceName);
    BLEDevice::setMTU(247);
    BLEDevice::setPower(ESP_PWR_LVL_P9);
    BLEDevice::setPower(ESP_PWR_LVL_P9, ESP_BLE_PWR_TYPE_ADV);
    BLEDevice::setPower(ESP_PWR_LVL_P9, ESP_BLE_PWR_TYPE_SCAN);
    bleServer = BLEDevice::createServer();
    bleServer->setCallbacks(new ServerCallbacks());

    BLEService *service = bleServer->createService(kServiceUuid);
    txChar = service->createCharacteristic(kTxUuid, BLECharacteristic::PROPERTY_NOTIFY);
#if defined(CONFIG_BLUEDROID_ENABLED)
    txChar->addDescriptor(new BLE2902());
#endif

    BLECharacteristic *rxChar = service->createCharacteristic(
        kRxUuid, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    rxChar->setCallbacks(new RxCallbacks());
    service->start();

    BLEAdvertising *advertising = BLEDevice::getAdvertising();
    advertising->addServiceUUID(kServiceUuid);
    advertising->setScanResponse(true);
    BLEDevice::startAdvertising();
    Serial.println("BLE advertising as ESP32-IMU");
}

void sendFrame(const uint8_t *frame, size_t length) {
    Serial.write(frame, length);

    if (!deviceConnected || txChar == nullptr || bleServer == nullptr) {
        return;
    }

    uint16_t mtu = bleServer->getPeerMTU(bleServer->getConnId());
    if (mtu < 23) {
        mtu = 23;
    }
    const size_t maxPayload = (size_t)mtu - 3;

    if (length <= maxPayload) {
        txChar->setValue(frame, length);
        txChar->notify();
        return;
    }

    const size_t chunkPayload = maxPayload - 1;  // one byte for the envelope
    size_t offset = 0;
    bool first = true;
    while (offset < length) {
        const size_t remaining = length - offset;
        const size_t take = remaining < chunkPayload ? remaining : chunkPayload;
        chunkBuffer[0] = first ? 0x01 : 0x02;
        memcpy(&chunkBuffer[1], frame + offset, take);
        txChar->setValue(chunkBuffer, take + 1);
        txChar->notify();
        offset += take;
        first = false;
        if (offset < length) {
            delay(8);
        }
    }
}

uint64_t currentTimestampMs() {
    if (!timeValid) {
        return 0;
    }
    const int64_t now = (int64_t)millis() + timeOffsetMs;
    return now > 0 ? (uint64_t)now : 0;
}

void flushImu(bool partial) {
    if (rowCount == 0) {
        return;
    }

    const uint16_t newestTick = (uint16_t)(nextTick - 1);
    const size_t length = telemetry::encodeImu(
        frameBuffer, sizeof(frameBuffer), deviceId, imuSequence, currentTimestampMs(),
        millis(), newestTick, rows, rowCount, 0);
    if (length == 0) {
        rowCount = 0;
        return;
    }

    sendFrame(frameBuffer, length);
    ++imuSequence;
    rowCount = 0;

    if (partial) {
        Serial.println("[IMU] partial batch flushed");
    }
}

void flushTemperature() {
    TemperatureReading reading;
    taskENTER_CRITICAL(&g_temperatureMux);
    reading = g_temperature;
    taskEXIT_CRITICAL(&g_temperatureMux);

    if (reading.version == lastTemperatureVersion) {
        return;
    }
    lastTemperatureVersion = reading.version;

    const uint8_t sensorStatus = reading.valid ? telemetry::kTempAmbientValid : 0;
    const int16_t ambient = reading.valid ? telemetry::centiCelsius(reading.ambient_c) : 0;

    const size_t length = telemetry::encodeTemperature(
        frameBuffer, sizeof(frameBuffer), deviceId, temperatureSequence,
        currentTimestampMs(), millis(), ambient, 0, sensorStatus, 0);
    if (length == 0) {
        return;
    }

    sendFrame(frameBuffer, length);
    ++temperatureSequence;
}

uint8_t currentLedState() {
    if (campaignActive) {
        return 2;  // beacon
    }
    if (!mpuReady || !ntcReady) {
        return 3;  // error
    }
    if (!deviceConnected) {
        return 1;  // heartbeat while advertising
    }
    return 0;  // off
}

void flushStatus() {
    const uint32_t now = millis();
    if (!statusDirty && (now - lastStatusMs) < 1000) {
        return;
    }
    statusDirty = false;
    lastStatusMs = now;

    uint8_t beaconFlags = 0;
    if (beaconRemaining > 0 || beaconOn) {
        beaconFlags |= telemetry::kBeaconActive;
    }
    if (campaignActive) {
        beaconFlags |= telemetry::kBeaconCampaign;
    }

    uint8_t errorCode = 0;
    if (!mpuReady) {
        errorCode |= 0x01;
    }
    if (!ntcReady) {
        errorCode |= 0x02;
    }

    const size_t length = telemetry::encodeStatus(
        frameBuffer, sizeof(frameBuffer), deviceId, statusSequence, currentTimestampMs(),
        now, currentLedState(), beaconFlags, beaconFlashes, beaconRemaining, lastCommand,
        lastResult, 0, errorCode, 0);
    if (length == 0) {
        return;
    }

    sendFrame(frameBuffer, length);
    ++statusSequence;
}

void startBeacon(uint8_t flashes) {
    campaignActive = true;
    campaignEndMs = millis() + kBeaconWindowMs;
    beaconFlashes = flashes;
    beaconRemaining = 0;
    beaconOn = false;
    beaconNextMs = millis();
    nextBurstMs = millis();
    statusDirty = true;
}

void processCommand(const char *line) {
    if (strncmp(line, "PRED:", 5) == 0) {
        const char *label = line + 5;
        while (*label == ' ') label++;
        predBlinksRemaining = blinksForLabel(label);
        predBlinkOn = false;
        predBlinkNextMs = millis();
        lastCommand = kCommandPred;
        lastResult = kResultOk;
        statusDirty = true;
        return;
    }

    if (strncmp(line, "BEACON:", 7) == 0) {
        char *end = nullptr;
        const long value = strtol(line + 7, &end, 10);
        if (end == line + 7 || value < 0 || value > kBeaconMaxFlashes) {
            lastCommand = kCommandBeacon;
            lastResult = kResultRejected;
            statusDirty = true;
            return;
        }
        startBeacon(value == 0 ? 3 : (uint8_t)value);
        lastCommand = kCommandBeacon;
        lastResult = kResultOk;
        statusDirty = true;
        return;
    }

    if (strncmp(line, "TIME:", 5) == 0) {
        char *end = nullptr;
        const long long value = strtoll(line + 5, &end, 10);
        if (end == line + 5 || value <= 0) {
            lastCommand = kCommandTimeSync;
            lastResult = kResultRejected;
            statusDirty = true;
            return;
        }
        timeOffsetMs = (int64_t)value - (int64_t)millis();
        timeValid = true;
        lastCommand = kCommandTimeSync;
        lastResult = kResultOk;
        statusDirty = true;
    }
}

void serviceSerialCommands() {
    while (Serial.available() > 0) {
        const char ch = (char)Serial.read();
        if (ch == '\n' || ch == '\r') {
            if (serialLen > 0) {
                serialLine[serialLen] = '\0';
                processCommand(serialLine);
                serialLen = 0;
            }
        } else if (serialLen < sizeof(serialLine) - 1) {
            serialLine[serialLen++] = ch;
        }
    }
}

void serviceLed() {
    const uint32_t now = millis();

    if (predBlinksRemaining > 0) {
        if (static_cast<int32_t>(now - predBlinkNextMs) >= 0) {
            predBlinkOn = !predBlinkOn;
            ledWrite(predBlinkOn);
            if (predBlinkOn) {
                predBlinkNextMs = now + kPredBlinkOnMs;
            } else {
                --predBlinksRemaining;
                predBlinkNextMs = now + kPredBlinkOffMs;
            }
        }
        return;
    }

    if (campaignActive) {
        if (static_cast<int32_t>(now - campaignEndMs) >= 0) {
            campaignActive = false;
            beaconRemaining = 0;
            beaconOn = false;
            ledWrite(false);
            statusDirty = true;
        } else {
            if (beaconRemaining == 0 && !beaconOn &&
                static_cast<int32_t>(now - nextBurstMs) >= 0) {
                beaconRemaining = beaconFlashes;
                beaconOn = false;
                beaconNextMs = now;
                statusDirty = true;
            }

            if (beaconRemaining > 0 || beaconOn) {
                if (static_cast<int32_t>(now - beaconNextMs) >= 0) {
                    beaconOn = !beaconOn;
                    ledWrite(beaconOn);
                    if (beaconOn) {
                        beaconNextMs = now + kBeaconOnMs;
                    } else {
                        if (beaconRemaining > 0) {
                            --beaconRemaining;
                        }
                        beaconNextMs = now + kBeaconOffMs;
                        if (beaconRemaining == 0) {
                            nextBurstMs = now + kBeaconGapMs;
                            statusDirty = true;
                        }
                    }
                }
                return;
            }
        }
    }

    if (deviceConnected) {
        ledWrite(false);
        return;
    }

    const uint8_t burstCount = mpuReady ? 1 : kErrorBlinks;
    const uint16_t onMs = mpuReady ? kHeartbeatMs : kErrorBlinkOnMs;
    const uint16_t offMs = mpuReady ? kHeartbeatMs : kErrorBlinkOffMs;
    const uint32_t cycleMs = mpuReady ? kHeartbeatCycleMs : kErrorCycleMs;

    if (static_cast<int32_t>(now - bgCycleStart) >= static_cast<int32_t>(cycleMs)) {
        bgCycleStart = now;
        bgBlinksDone = 0;
        bgBlinkOn = false;
        bgBlinkNextMs = now;
    }

    if (bgBlinksDone >= burstCount) {
        ledWrite(false);
        return;
    }

    if (static_cast<int32_t>(now - bgBlinkNextMs) >= 0) {
        bgBlinkOn = !bgBlinkOn;
        ledWrite(bgBlinkOn);
        if (bgBlinkOn) {
            bgBlinkNextMs = now + onMs;
        } else {
            ++bgBlinksDone;
            bgBlinkNextMs = now + offMs;
        }
    }
}

void ntcTask(void *) {
    uint32_t lastLogMs = 0;
    uint32_t nextMs = millis();
    for (;;) {
        float celsius = 0.0f;
        const bool ok = ntc.read(celsius);

        taskENTER_CRITICAL(&g_temperatureMux);
        g_temperature.ambient_c = celsius;
        g_temperature.valid = ok;
        g_temperature.at_ms = millis();
        ++g_temperature.version;
        taskEXIT_CRITICAL(&g_temperatureMux);

        if (!ok && (millis() - lastLogMs) >= 5000) {
            lastLogMs = millis();
            Serial.printf("NTC read failed: %s mv=%.1f\n", ntc.lastError(),
                          ntc.lastMillivolts());
        }

        // Keep a fixed period even though the filtered read takes ~128 ms.
        nextMs += kNtcPeriodMs;
        const int32_t remaining = static_cast<int32_t>(nextMs - millis());
        vTaskDelay(pdMS_TO_TICKS(remaining > 0 ? remaining : 1));
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    // The USB CDC waits up to 20 x 100 ms for a host that has the port
    // enumerated but never reads it, which starves the sample loop when the
    // collar runs on USB power without a monitor. Never block on the log.
    Serial.setTxTimeoutMs(0);
    ledWrite(true);
    delay(1000);
    ledWrite(false);

    Wire.begin(kI2cSdaPin, kI2cSclPin);
    Wire.setClock(100000);

    esp_read_mac(deviceId, ESP_MAC_WIFI_STA);
    Serial.printf("Soksat Human Demo collar %02X:%02X:%02X:%02X:%02X:%02X\n", deviceId[0],
                  deviceId[1], deviceId[2], deviceId[3], deviceId[4], deviceId[5]);
    Serial.printf("DevEUI %02X%02X%02XFFFE%02X%02X%02X\n", deviceId[0], deviceId[1],
                  deviceId[2], deviceId[3], deviceId[4], deviceId[5]);

    mpuReady = initMpu();
    if (!mpuReady) {
        mpuRetryAt = millis() + 2000;
        Serial.println("MPU6050 not ready - will retry");
    }

    ntcReady = ntc.begin();
    if (ntcReady) {
        Serial.println("NTC ready");
    } else {
        Serial.printf("NTC init failed: %s\n", ntc.lastError());
    }

    setupBle();
    xTaskCreate(ntcTask, "ntc", 4096, nullptr, 1, nullptr);

    nextSampleUs = micros();
    lastSampleMs = millis();
    statusDirty = true;
}

void loop() {
    if (restartAdvertising) {
        restartAdvertising = false;
        delay(500);
        BLEDevice::startAdvertising();
        Serial.println("BLE re-advertising");
    }

    if (!mpuReady && millis() >= mpuRetryAt) {
        mpuReady = initMpu();
        mpuRetryAt = mpuReady ? 0 : millis() + 2000;
        statusDirty = true;
        Serial.println(mpuReady ? "MPU6050 recovered" : "MPU6050 retry failed");
    }

    if (g_commandPending) {
        char line[sizeof(g_pendingCommand)];
        taskENTER_CRITICAL(&g_commandMux);
        strcpy(line, g_pendingCommand);
        g_commandPending = false;
        taskEXIT_CRITICAL(&g_commandMux);
        processCommand(line);
    }

    serviceSerialCommands();
    serviceLed();

    const uint32_t nowUs = micros();
    if (static_cast<int32_t>(nowUs - nextSampleUs) >= 0) {
        nextSampleUs += kSamplePeriodUs;
        if (static_cast<int32_t>(nowUs - nextSampleUs) >
            static_cast<int32_t>(kSamplePeriodUs * 5)) {
            nextSampleUs = nowUs + kSamplePeriodUs;
        }

        if (mpuReady) {
            telemetry::ImuSample sample{};
            mpu.getMotion6(&sample.ax, &sample.ay, &sample.az, &sample.gx, &sample.gy,
                           &sample.gz);

            rows[rowCount++] = sample;
            ++nextTick;
            lastSampleMs = millis();

            if (rowCount >= telemetry::kImuMaxRows) {
                flushImu(false);
            }
        }
    }

    if (rowCount > 0 && (millis() - lastSampleMs) >= kIdleFlushMs) {
        flushImu(true);
    }

    flushTemperature();
    flushStatus();

    delay(1);
}
