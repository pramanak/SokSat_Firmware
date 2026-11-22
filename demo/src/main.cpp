#include <Arduino.h>

// Human Demo collar firmware (COM-01).
// Telemetry frame encoding is added in the next commits.

void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.println("Soksat Human Demo collar");
}

void loop() {
}
