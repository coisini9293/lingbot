#include <Arduino.h>

void setup()
{
    Serial.begin(115200);
    delay(1000);
    Serial.println("This old UART self-test sketch is disabled.");
    Serial.println("Use esp32_chassis_lift_sender and esp32_chassis_lift_receiver instead.");
}

void loop()
{
    delay(1000);
}
