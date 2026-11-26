#pragma once

#include <stddef.h>
#include <stdint.h>

/**
 * COM-01 telemetry frame encoders.
 *
 * Pure C++ (no Arduino dependency) so the wire format can be reused and
 * tested independently. See demo/docs/telemetry-payload.md.
 */
namespace telemetry {

constexpr uint8_t kMagic = 0xA5;
constexpr uint8_t kVersion = 0x01;

constexpr uint8_t kTypeImu = 0x01;
constexpr uint8_t kTypeTemperature = 0x02;
constexpr uint8_t kTypeStatus = 0x03;

constexpr uint8_t kFlagTimeValid = 1U << 0;
constexpr uint8_t kFlagDataValid = 1U << 1;
constexpr uint8_t kFlagPartialBatch = 1U << 2;

constexpr uint8_t kTempAmbientValid = 1U << 0;
constexpr uint8_t kTempObjectValid = 1U << 1;
constexpr uint8_t kTempOverflow = 1U << 2;

constexpr uint8_t kBeaconActive = 1U << 0;
constexpr uint8_t kBeaconCampaign = 1U << 1;
constexpr uint8_t kBeaconBatteryValid = 1U << 2;

constexpr uint8_t kImuMaxRows = 17;
constexpr size_t kHeaderSize = 25;
constexpr size_t kCrcSize = 2;
constexpr size_t kImuBodyHeader = 3;
constexpr size_t kImuRowSize = 12;
constexpr size_t kTemperatureBodySize = 5;
constexpr size_t kStatusBodySize = 10;

constexpr size_t kImuFrameSize = kHeaderSize + kImuBodyHeader + kImuRowSize * kImuMaxRows + kCrcSize;
constexpr size_t kTemperatureFrameSize = kHeaderSize + kTemperatureBodySize + kCrcSize;
constexpr size_t kStatusFrameSize = kHeaderSize + kStatusBodySize + kCrcSize;

static_assert(kImuFrameSize == 234, "IMU frame size must match the COM-01 contract");
static_assert(kTemperatureFrameSize == 32, "temperature frame size must match the COM-01 contract");
static_assert(kStatusFrameSize == 37, "status frame size must match the COM-01 contract");

struct ImuSample {
    int16_t ax;
    int16_t ay;
    int16_t az;
    int16_t gx;
    int16_t gy;
    int16_t gz;
};

/** CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection. */
uint16_t crc16(const uint8_t *data, size_t length);

/**
 * Encode one IMU batch.
 *
 * @return frame size, or 0 when the arguments are invalid.
 */
size_t encodeImu(uint8_t *out, size_t capacity, const uint8_t deviceId[6],
                 uint16_t sequenceNumber, uint64_t timestamp, uint32_t uptimeMs,
                 uint16_t tick, const ImuSample *rows, uint8_t rowCount,
                 uint8_t flags = 0);

/** Encode one temperature frame; values are in 0.01 degrees Celsius. */
size_t encodeTemperature(uint8_t *out, size_t capacity, const uint8_t deviceId[6],
                         uint16_t sequenceNumber, uint64_t timestamp,
                         uint32_t uptimeMs, int16_t ambientCenti,
                         int16_t objectCenti, uint8_t sensorStatus,
                         uint8_t flags = 0);

/** Encode one status/LED frame. */
size_t encodeStatus(uint8_t *out, size_t capacity, const uint8_t deviceId[6],
                    uint16_t sequenceNumber, uint64_t timestamp, uint32_t uptimeMs,
                    uint8_t ledState, uint8_t beaconFlags, uint8_t flashesTotal,
                    uint8_t flashesRemaining, uint8_t lastCommand,
                    uint8_t lastResult, uint16_t batteryMv, uint8_t errorCode,
                    uint8_t flags = 0);

/** Convert Celsius to the 0.01 degree wire unit. */
int16_t centiCelsius(float celsius);

}  // namespace telemetry
