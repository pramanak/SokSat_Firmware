#include "telemetry_packet.h"

#include <math.h>
#include <string.h>

namespace telemetry {
namespace {

void putU16(uint8_t *&cursor, uint16_t value) {
    cursor[0] = (uint8_t)(value >> 8);
    cursor[1] = (uint8_t)(value & 0xFFU);
    cursor += 2;
}

void putU32(uint8_t *&cursor, uint32_t value) {
    cursor[0] = (uint8_t)(value >> 24);
    cursor[1] = (uint8_t)(value >> 16);
    cursor[2] = (uint8_t)(value >> 8);
    cursor[3] = (uint8_t)(value & 0xFFU);
    cursor += 4;
}

void putU64(uint8_t *&cursor, uint64_t value) {
    putU32(cursor, (uint32_t)(value >> 32));
    putU32(cursor, (uint32_t)(value & 0xFFFFFFFFULL));
}

void putI16(uint8_t *&cursor, int16_t value) {
    putU16(cursor, (uint16_t)value);
}

uint8_t *beginFrame(uint8_t *out, uint8_t type, uint8_t flags,
                    const uint8_t deviceId[6], uint16_t sequenceNumber,
                    uint64_t timestamp, uint32_t uptimeMs, uint8_t bodyLength) {
    uint8_t *cursor = out;
    *cursor++ = kMagic;
    *cursor++ = kVersion;
    *cursor++ = type;
    *cursor++ = flags;
    memcpy(cursor, deviceId, 6);
    cursor += 6;
    putU16(cursor, sequenceNumber);
    putU64(cursor, timestamp);
    putU32(cursor, uptimeMs);
    *cursor++ = bodyLength;
    return cursor;
}

size_t finishFrame(uint8_t *out, uint8_t *end) {
    const size_t length = (size_t)(end - out);
    const uint16_t crc = crc16(out, length);
    end[0] = (uint8_t)(crc >> 8);
    end[1] = (uint8_t)(crc & 0xFFU);
    return length + kCrcSize;
}

uint8_t defaultFlags(uint64_t timestamp, bool dataValid) {
    uint8_t flags = dataValid ? kFlagDataValid : 0U;
    if (timestamp != 0) {
        flags |= kFlagTimeValid;
    }
    return flags;
}

}  // namespace

uint16_t crc16(const uint8_t *data, size_t length) {
    uint16_t crc = 0xFFFF;
    for (size_t index = 0; index < length; ++index) {
        crc ^= (uint16_t)data[index] << 8;
        for (uint8_t bit = 0; bit < 8; ++bit) {
            if (crc & 0x8000U) {
                crc = (uint16_t)((crc << 1) ^ 0x1021U);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

int16_t centiCelsius(float celsius) {
    const long scaled = lroundf(celsius * 100.0f);
    if (scaled > 32767L) {
        return 32767;
    }
    if (scaled < -32768L) {
        return -32768;
    }
    return (int16_t)scaled;
}

size_t encodeImu(uint8_t *out, size_t capacity, const uint8_t deviceId[6],
                 uint16_t sequenceNumber, uint64_t timestamp, uint32_t uptimeMs,
                 uint16_t tick, const ImuSample *rows, uint8_t rowCount,
                 uint8_t flags) {
    if (out == nullptr || deviceId == nullptr || rows == nullptr) {
        return 0;
    }
    if (rowCount < 1 || rowCount > kImuMaxRows) {
        return 0;
    }

    const size_t bodyLength = kImuBodyHeader + kImuRowSize * rowCount;
    const size_t total = kHeaderSize + bodyLength + kCrcSize;
    if (capacity < total) {
        return 0;
    }

    if (flags == 0) {
        flags = defaultFlags(timestamp, true);
        if (rowCount < kImuMaxRows) {
            flags |= kFlagPartialBatch;
        }
    }

    uint8_t *cursor = beginFrame(out, kTypeImu, flags, deviceId, sequenceNumber,
                                 timestamp, uptimeMs, (uint8_t)bodyLength);
    putU16(cursor, tick);
    *cursor++ = rowCount;
    for (uint8_t index = 0; index < rowCount; ++index) {
        putI16(cursor, rows[index].ax);
        putI16(cursor, rows[index].ay);
        putI16(cursor, rows[index].az);
        putI16(cursor, rows[index].gx);
        putI16(cursor, rows[index].gy);
        putI16(cursor, rows[index].gz);
    }
    return finishFrame(out, cursor);
}

size_t encodeTemperature(uint8_t *out, size_t capacity, const uint8_t deviceId[6],
                         uint16_t sequenceNumber, uint64_t timestamp,
                         uint32_t uptimeMs, int16_t ambientCenti,
                         int16_t objectCenti, uint8_t sensorStatus,
                         uint8_t flags) {
    if (out == nullptr || deviceId == nullptr) {
        return 0;
    }
    if (capacity < kTemperatureFrameSize) {
        return 0;
    }

    if (flags == 0) {
        flags = defaultFlags(timestamp, (sensorStatus & 0x03U) != 0U);
    }

    uint8_t *cursor = beginFrame(out, kTypeTemperature, flags, deviceId,
                                 sequenceNumber, timestamp, uptimeMs,
                                 (uint8_t)kTemperatureBodySize);
    putI16(cursor, ambientCenti);
    putI16(cursor, objectCenti);
    *cursor++ = sensorStatus;
    return finishFrame(out, cursor);
}

size_t encodeStatus(uint8_t *out, size_t capacity, const uint8_t deviceId[6],
                    uint16_t sequenceNumber, uint64_t timestamp, uint32_t uptimeMs,
                    uint8_t ledState, uint8_t beaconFlags, uint8_t flashesTotal,
                    uint8_t flashesRemaining, uint8_t lastCommand,
                    uint8_t lastResult, uint16_t batteryMv, uint8_t errorCode,
                    uint8_t flags) {
    if (out == nullptr || deviceId == nullptr) {
        return 0;
    }
    if (capacity < kStatusFrameSize) {
        return 0;
    }

    if (flags == 0) {
        flags = defaultFlags(timestamp, true);
    }

    uint8_t *cursor = beginFrame(out, kTypeStatus, flags, deviceId, sequenceNumber,
                                 timestamp, uptimeMs, (uint8_t)kStatusBodySize);
    *cursor++ = ledState;
    *cursor++ = beaconFlags;
    *cursor++ = flashesTotal;
    *cursor++ = flashesRemaining;
    *cursor++ = lastCommand;
    *cursor++ = lastResult;
    putU16(cursor, batteryMv);
    *cursor++ = errorCode;
    *cursor++ = 0;
    return finishFrame(out, cursor);
}

}  // namespace telemetry
