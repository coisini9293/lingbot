#include <Arduino.h>

static constexpr uint8_t ADC_PIN = 34;
static constexpr uint8_t SAMPLE_COUNT = 32;

void setup()
{
  Serial.begin(115200);
  delay(500);

  analogReadResolution(12);
  analogSetPinAttenuation(ADC_PIN, ADC_11db);
  pinMode(ADC_PIN, INPUT);

  Serial.println("=== ESP32 GPIO34 ADC1_CH6 TEST ===");
  Serial.println("Measure GPIO34 relative to this ESP32 GND");
}

void loop()
{
  uint32_t rawSum = 0;

  for (uint8_t sample = 0; sample < SAMPLE_COUNT; sample++)
  {
    rawSum += (uint16_t)analogRead(ADC_PIN);
    delayMicroseconds(100);
  }

  const uint16_t raw =
    (uint16_t)((rawSum + (SAMPLE_COUNT / 2U)) / SAMPLE_COUNT);
  const uint32_t millivolts = analogReadMilliVolts(ADC_PIN);

  Serial.print("GPIO34,raw=");
  Serial.print(raw);
  Serial.print(",millivolts=");
  Serial.println(millivolts);
  delay(200);
}
