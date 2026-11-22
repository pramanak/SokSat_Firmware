#include <Arduino.h>
#include <Wire.h>

#include "mlx_sensor.h"

namespace {

MlxSensor mlx;
SemaphoreHandle_t i2cMutex = nullptr;

struct TemperatureReading {
    float ambient_c;
    float object_c;
    bool valid;
    uint32_t at_ms;
};

TemperatureReading g_temperature{0.0f, 0.0f, false, 0};
portMUX_TYPE g_temperatureMux = portMUX_INITIALIZER_UNLOCKED;

void mlxTask(void *) {
    for (;;) {
        float ambient = 0.0f;
        float object = 0.0f;
        bool ok = false;

        if (xSemaphoreTake(i2cMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
            ok = mlx.read(ambient, object);
            xSemaphoreGive(i2cMutex);
        }

        taskENTER_CRITICAL(&g_temperatureMux);
        g_temperature.ambient_c = ambient;
        g_temperature.object_c = object;
        g_temperature.valid = ok;
        g_temperature.at_ms = millis();
        taskEXIT_CRITICAL(&g_temperatureMux);

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

}  // namespace

void setup() {
    Serial.begin(115200);
    delay(300);

    Serial.println("Soksat Human Demo collar");

    Wire.begin(21, 22);
    Wire.setClock(100000);
    i2cMutex = xSemaphoreCreateMutex();

    if (mlx.begin()) {
        Serial.println("MLX90632 ready");
    } else {
        Serial.printf("MLX90632 init failed: %s\n", mlx.lastError());
    }

    xTaskCreatePinnedToCore(mlxTask, "mlx", 6144, nullptr, 1, nullptr, 0);
}

void loop() {
    static uint32_t last_log_ms = 0;
    if (millis() - last_log_ms >= 1000) {
        last_log_ms = millis();

        TemperatureReading reading;
        taskENTER_CRITICAL(&g_temperatureMux);
        reading = g_temperature;
        taskEXIT_CRITICAL(&g_temperatureMux);

        if (reading.valid) {
            Serial.printf("MLX ambient=%.2f C object=%.2f C\n", reading.ambient_c,
                          reading.object_c);
        } else {
            Serial.printf("MLX reading invalid: %s\n", mlx.lastError());
        }
    }

    delay(10);
}
