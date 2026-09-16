#include <Arduino.h>
#include "BluetoothSerial.h"

BluetoothSerial SerialBT;

static constexpr const char* TX_BT_DEVICE_NAME = "ESP32_POT_TX";
static constexpr const char* RECEIVER_BT_MAC = "E8:6B:EA:C5:CB:F6";
static constexpr const char* BT_PIN = "1234";

// Read four 0-3.3V potentiometers with ESP32 ADC1.
//
// Recommended wiring for classic ESP32 Dev Module:
//   POT1 wiper -> GPIO32 / ADC1_CH4
//   POT2 wiper -> GPIO33 / ADC1_CH5
//   POT3 wiper -> GPIO34 / ADC1_CH6
//   POT4 wiper -> GPIO35 / ADC1_CH7
//
// For each potentiometer:
//   one side -> ESP32 3V3
//   other side -> ESP32 GND
//   middle pin/wiper -> the ADC GPIO above

static constexpr uint8_t POT_COUNT = 4;
static constexpr uint8_t POT_PINS[POT_COUNT] = {32, 33, 34, 35};
static constexpr const char* POT_NAMES[POT_COUNT] = {"POT1", "POT2", "POT3", "POT4"};

static constexpr uint8_t ADC_BITS = 12;
static constexpr uint16_t ADC_MAX_VALUE = (1U << ADC_BITS) - 1U;
static constexpr float ADC_INPUT_MAX_VOLTAGE = 3.3f;
static constexpr uint8_t ADC_MEDIAN_SAMPLE_COUNT = 5;
static constexpr uint32_t PRINT_INTERVAL_MS = 100;
static constexpr uint32_t CONNECT_RETRY_MS = 3000;

// Sender midpoint calibration.
// Measured sender midpoint raw values:
//   POT1=1979, POT2=1874, POT3=2132, POT4=1823
// Raw values that make the receiver stay at its midpoint:
//   POT1=2101, POT2=1982, POT3=2270, POT4=2005
// Therefore the sender adds these offsets before sending.
static constexpr int16_t POT_RAW_OFFSETS[POT_COUNT] = {122, 108, 138, 182};

uint32_t lastPrintMs = 0;
uint32_t lastConnectTryMs = 0;
uint32_t packetSeq = 0;
bool bluetoothStarted = false;
bool lastBtConnected = false;
bool receiverMacValid = false;
uint8_t receiverMac[6] = {0};

uint16_t readAdcMedian5(uint8_t pin) {
  uint16_t samples[ADC_MEDIAN_SAMPLE_COUNT];

  // Discard one reading after changing channels so the ADC can settle.
  (void)analogRead(pin);
  delayMicroseconds(100);

  for (uint8_t i = 0; i < ADC_MEDIAN_SAMPLE_COUNT; ++i) {
    samples[i] = static_cast<uint16_t>(analogRead(pin));
    delayMicroseconds(200);
  }

  // Five-point median rejects up to two isolated spikes without IIR history.
  for (uint8_t i = 1; i < ADC_MEDIAN_SAMPLE_COUNT; ++i) {
    const uint16_t value = samples[i];
    uint8_t insert = i;
    while (insert > 0 && samples[insert - 1] > value) {
      samples[insert] = samples[insert - 1];
      --insert;
    }
    samples[insert] = value;
  }

  return samples[ADC_MEDIAN_SAMPLE_COUNT / 2];
}

float rawToVoltage(uint16_t raw) {
  return (static_cast<float>(raw) * ADC_INPUT_MAX_VOLTAGE) / ADC_MAX_VALUE;
}

uint8_t rawToPercent(uint16_t raw) {
  return static_cast<uint8_t>((static_cast<uint32_t>(raw) * 100U + ADC_MAX_VALUE / 2U) / ADC_MAX_VALUE);
}

uint16_t applyPotOffset(uint8_t index, uint16_t raw) {
  int corrected = static_cast<int>(raw) + POT_RAW_OFFSETS[index];
  if (corrected < 0) corrected = 0;
  if (corrected > ADC_MAX_VALUE) corrected = ADC_MAX_VALUE;
  return static_cast<uint16_t>(corrected);
}

bool parseMacAddress(const char* text, uint8_t mac[6]) {
  int values[6];
  const int matched = sscanf(text,
                             "%x:%x:%x:%x:%x:%x",
                             &values[0],
                             &values[1],
                             &values[2],
                             &values[3],
                             &values[4],
                             &values[5]);

  if (matched != 6) {
    return false;
  }

  bool allZero = true;
  for (uint8_t i = 0; i < 6; ++i) {
    if (values[i] < 0 || values[i] > 255) {
      return false;
    }
    mac[i] = static_cast<uint8_t>(values[i]);
    if (mac[i] != 0) {
      allZero = false;
    }
  }

  return !allZero;
}

void connectToReceiver() {
  if (!bluetoothStarted || !receiverMacValid || SerialBT.connected()) {
    return;
  }

  Serial.println("[BT] Connecting to receiver...");
  const bool ok = SerialBT.connect(receiverMac);
  Serial.println(ok ? "[BT] Connect request OK." : "[BT] Connect request failed.");
}

void printBtConnectionState() {
  if (!bluetoothStarted) {
    return;
  }

  const bool connected = SerialBT.connected();
  if (connected != lastBtConnected) {
    Serial.println(connected ? "[BT] Receiver connected." : "[BT] Receiver disconnected.");
    lastBtConnected = connected;
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  analogReadResolution(ADC_BITS);

  for (uint8_t i = 0; i < POT_COUNT; ++i) {
    pinMode(POT_PINS[i], INPUT);
    analogSetPinAttenuation(POT_PINS[i], ADC_11db);
  }

  Serial.println();
  Serial.println("=== ESP32 4-Potentiometer ADC Reader ===");
  Serial.println("Baud: 115200");
  Serial.println("ADC : 12-bit, ADC_11db attenuation, expected input 0-3.3V");
  Serial.println("Filter: five-point median; no IIR or moving average history");
  Serial.println("Pins: POT1=GPIO32, POT2=GPIO33, POT3=GPIO34, POT4=GPIO35");
  Serial.println("Voltage format: [VOLTAGE] POT1=0.000V POT2=0.000V POT3=0.000V POT4=0.000V");
  Serial.println("Detail format : [ADC] name raw voltage percent");
  Serial.println("Calibrated raw: raw + offset, used for Bluetooth packet.");
  Serial.println("BT packet     : POT,seq,raw1,raw2,raw3,raw4");

  bluetoothStarted = SerialBT.begin(TX_BT_DEVICE_NAME, true);
  if (bluetoothStarted) {
    SerialBT.setPin(BT_PIN, strlen(BT_PIN));
    Serial.printf("[BT] Sender started as %s, PIN=%s\n", TX_BT_DEVICE_NAME, BT_PIN);
    receiverMacValid = parseMacAddress(RECEIVER_BT_MAC, receiverMac);
    if (receiverMacValid) {
      connectToReceiver();
    } else {
      Serial.println("[BT] Invalid receiver address setting.");
    }
  } else {
    Serial.println("[BT] Bluetooth start failed, serial monitor output still works.");
  }
}

void loop() {
  const uint32_t now = millis();

  printBtConnectionState();
  if (bluetoothStarted && !SerialBT.connected() && now - lastConnectTryMs >= CONNECT_RETRY_MS) {
    lastConnectTryMs = now;
    connectToReceiver();
  }

  if (now - lastPrintMs < PRINT_INTERVAL_MS) {
    delay(2);
    return;
  }
  lastPrintMs = now;

  uint16_t rawValues[POT_COUNT];
  uint16_t sendRawValues[POT_COUNT];
  float voltages[POT_COUNT];
  uint8_t percents[POT_COUNT];

  for (uint8_t i = 0; i < POT_COUNT; ++i) {
    // Bluetooth path: ADC -> five-point median -> calibration offset -> packet.
    rawValues[i] = readAdcMedian5(POT_PINS[i]);
    sendRawValues[i] = applyPotOffset(i, rawValues[i]);
    voltages[i] = rawToVoltage(rawValues[i]);
    percents[i] = rawToPercent(rawValues[i]);
  }

  Serial.printf("[VOLTAGE] POT1=%.3fV POT2=%.3fV POT3=%.3fV POT4=%.3fV\n",
                voltages[0],
                voltages[1],
                voltages[2],
                voltages[3]);
  Serial.printf("[POT-RAW] POT1=%u POT2=%u POT3=%u POT4=%u\n",
                rawValues[0],
                rawValues[1],
                rawValues[2],
                rawValues[3]);
  Serial.printf("[POT-CAL] POT1=%u POT2=%u POT3=%u POT4=%u offset=%d,%d,%d,%d\n",
                sendRawValues[0],
                sendRawValues[1],
                sendRawValues[2],
                sendRawValues[3],
                POT_RAW_OFFSETS[0],
                POT_RAW_OFFSETS[1],
                POT_RAW_OFFSETS[2],
                POT_RAW_OFFSETS[3]);

  char packet[80];
  snprintf(packet,
           sizeof(packet),
           "POT,%lu,%u,%u,%u,%u",
           static_cast<unsigned long>(packetSeq++),
           sendRawValues[0],
           sendRawValues[1],
           sendRawValues[2],
           sendRawValues[3]);

  if (bluetoothStarted && SerialBT.connected()) {
    SerialBT.println(packet);
    Serial.print("[BT-TX] ");
  } else {
    Serial.print("[BT-OFFLINE] ");
  }
  Serial.println(packet);

  Serial.print("[ADC]");

  for (uint8_t i = 0; i < POT_COUNT; ++i) {
    Serial.printf(" %s raw=%4u voltage=%.3fV percent=%3u%%",
                  POT_NAMES[i],
                  rawValues[i],
                  voltages[i],
                  percents[i]);
  }

  Serial.println();
}
