#include <Arduino.h>
#include <string.h>
#include "BluetoothSerial.h"
#include "esp_bt_device.h"

BluetoothSerial SerialBT;

static constexpr char TX_BT_DEVICE_NAME[] = "ESP32_ARM14_POT_TX";
static constexpr char FW_VERSION[] = "2026-08-15-raw-adc-v8-nonblocking-bt";
static const uint8_t KNOWN_BOARD_BT_ADDRESSES[2][6] = {
  {0x68, 0x09, 0x47, 0x52, 0xED, 0x92},
  {0x68, 0x09, 0x47, 0x52, 0xCF, 0x7E}
};
static uint8_t receiverBtAddress[6] = {0};
static bool receiverAddressReady = false;

static constexpr uint8_t POT_COUNT = 14;
static constexpr uint16_t ADC_MAX_VALUE = 4095;
static constexpr uint8_t ADC_DIGITS = 4;
static constexpr uint8_t ADC_MEDIAN_SAMPLE_COUNT = 5;
static constexpr uint32_t SEND_PERIOD_MS = 20;
static constexpr uint32_t CONNECT_RETRY_MS = 1000;
static constexpr uint32_t TELEMETRY_PERIOD_MS = 1000;
static constexpr float ADC_SUPPLY_VOLTAGE = 3.3f;
static constexpr size_t FRAME_DATA_LEN = 1 + POT_COUNT * ADC_DIGITS;
static constexpr size_t FRAME_LEN = FRAME_DATA_LEN + 1 + 4;
static constexpr size_t FRAME_BUFFER_SIZE = FRAME_LEN + 2;

/* P0-P6 -> CAN1 left arm; P7-P13 -> CAN2 right arm. */
static const uint8_t POT_PINS[POT_COUNT] = {
  34, 39, 32, 33, 25, 26, 27,
  14, 12, 13, 4, 36, 2, 15
};

static uint16_t latestAdc[POT_COUNT] = {0};
static uint32_t lastSendMs = 0;
static uint32_t lastTelemetryMs = 0;
static uint32_t sentFrameCount = 0;
static volatile uint32_t btConnectAttemptCount = 0;
static volatile uint32_t btConnectFailureCount = 0;
static volatile bool btConnectInProgress = false;
static bool btConnectTaskStarted = false;

static void printMacBytes(const uint8_t *mac)
{
  if (mac == nullptr)
  {
    Serial.println("unknown");
    return;
  }
  for (uint8_t index = 0; index < 6; index++)
  {
    if (index > 0U)
    {
      Serial.print(':');
    }
    if (mac[index] < 0x10U)
    {
      Serial.print('0');
    }
    Serial.print(mac[index], HEX);
  }
  Serial.println();
}

static bool macEquals(const uint8_t *left, const uint8_t *right)
{
  if ((left == nullptr) || (right == nullptr))
  {
    return false;
  }
  for (uint8_t index = 0; index < 6; index++)
  {
    if (left[index] != right[index])
    {
      return false;
    }
  }
  return true;
}

static bool selectReceiverAddress()
{
  const uint8_t *local = esp_bt_dev_get_address();
  const uint8_t *remote = nullptr;

  if (macEquals(local, KNOWN_BOARD_BT_ADDRESSES[0]))
  {
    remote = KNOWN_BOARD_BT_ADDRESSES[1];
  }
  else if (macEquals(local, KNOWN_BOARD_BT_ADDRESSES[1]))
  {
    remote = KNOWN_BOARD_BT_ADDRESSES[0];
  }
  if (remote == nullptr)
  {
    return false;
  }
  memcpy(receiverBtAddress, remote, sizeof(receiverBtAddress));
  return true;
}

static uint16_t crc16Ccitt(const uint8_t *data, size_t length)
{
  uint16_t crc = 0xFFFFU;
  for (size_t index = 0; index < length; index++)
  {
    crc ^= (uint16_t)data[index] << 8;
    for (uint8_t bit = 0; bit < 8; bit++)
    {
      crc = (crc & 0x8000U) ?
        (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
    }
  }
  return crc;
}

static void configureAdcPins()
{
  analogReadResolution(12);
  for (uint8_t index = 0; index < POT_COUNT; index++)
  {
    pinMode(POT_PINS[index], INPUT);
    analogSetPinAttenuation(POT_PINS[index], ADC_11db);
  }
}

static uint16_t readRawAdc(uint8_t pin)
{
  uint16_t samples[ADC_MEDIAN_SAMPLE_COUNT];

  /* Let the ADC sample capacitor settle after switching from the prior pin. */
  (void)analogRead(pin);
  delayMicroseconds(80);

  for (uint8_t sample = 0; sample < ADC_MEDIAN_SAMPLE_COUNT; sample++)
  {
    int value = analogRead(pin);
    if (value < 0)
    {
      value = 0;
    }
    if (value > ADC_MAX_VALUE)
    {
      value = ADC_MAX_VALUE;
    }
    samples[sample] = (uint16_t)value;
    delayMicroseconds(20);
  }

  for (uint8_t index = 1; index < ADC_MEDIAN_SAMPLE_COUNT; index++)
  {
    const uint16_t value = samples[index];
    uint8_t insert = index;
    while ((insert > 0U) && (samples[insert - 1U] > value))
    {
      samples[insert] = samples[insert - 1U];
      insert--;
    }
    samples[insert] = value;
  }

  return samples[ADC_MEDIAN_SAMPLE_COUNT / 2U];
}

static size_t buildRawFrame(char *frame, size_t frameSize)
{
  static const char hex[] = "0123456789ABCDEF";
  size_t position = 0;
  uint16_t crc;

  if ((frame == nullptr) || (frameSize < FRAME_BUFFER_SIZE))
  {
    return 0;
  }
  frame[position++] = 'P';
  for (uint8_t index = 0; index < POT_COUNT; index++)
  {
    const uint16_t value = readRawAdc(POT_PINS[index]);
    latestAdc[index] = value;
    frame[position++] = (char)('0' + ((value / 1000U) % 10U));
    frame[position++] = (char)('0' + ((value / 100U) % 10U));
    frame[position++] = (char)('0' + ((value / 10U) % 10U));
    frame[position++] = (char)('0' + (value % 10U));
  }
  crc = crc16Ccitt((const uint8_t *)frame, FRAME_DATA_LEN);
  frame[position++] = '*';
  frame[position++] = hex[(crc >> 12) & 0x0FU];
  frame[position++] = hex[(crc >> 8) & 0x0FU];
  frame[position++] = hex[(crc >> 4) & 0x0FU];
  frame[position++] = hex[crc & 0x0FU];
  frame[position++] = '\n';
  frame[position] = '\0';
  return position;
}

static void bluetoothConnectTask(void *parameter)
{
  (void)parameter;
  while (true)
  {
    if (!receiverAddressReady)
    {
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }

    if (!SerialBT.connected())
    {
      btConnectInProgress = true;
      btConnectAttemptCount++;
      if (!SerialBT.connect(receiverBtAddress))
      {
        btConnectFailureCount++;
      }
      btConnectInProgress = false;
      vTaskDelay(pdMS_TO_TICKS(CONNECT_RETRY_MS));
      continue;
    }

    vTaskDelay(pdMS_TO_TICKS(200));
  }
}

static void sampleAndSend()
{
  char frame[FRAME_BUFFER_SIZE];
  const size_t length = buildRawFrame(frame, sizeof(frame));
  if ((length > 0U) && SerialBT.connected())
  {
    SerialBT.write((const uint8_t *)frame, length);
    sentFrameCount++;
  }
}

static void printRawAdcTelemetry()
{
  Serial.print("RAW_ADC");
  for (uint8_t index = 0; index < POT_COUNT; index++)
  {
    Serial.print(",P");
    Serial.print(index);
    Serial.print('=');
    Serial.print(latestAdc[index]);
  }
  Serial.println();
}

static void printTelemetry()
{
  Serial.print("VOLT");
  for (uint8_t index = 0; index < POT_COUNT; index++)
  {
    Serial.print(",P");
    Serial.print(index);
    Serial.print('=');
    Serial.print((float)latestAdc[index] * ADC_SUPPLY_VOLTAGE /
                 (float)ADC_MAX_VALUE, 3);
  }
  Serial.println();
  Serial.print("BT_SENT_RAW_FRAMES=");
  Serial.println(sentFrameCount);
  Serial.print("STATUS,FW=");
  Serial.print(FW_VERSION);
  Serial.print(",RAW_HZ=50,BT=");
  Serial.print(SerialBT.connected() ? "ON" : "OFF");
  Serial.print(",CONNECTING=");
  Serial.print(btConnectInProgress ? 1 : 0);
  Serial.print(",ATTEMPTS=");
  Serial.print(btConnectAttemptCount);
  Serial.print(",FAILURES=");
  Serial.print(btConnectFailureCount);
  Serial.print(",TASK=");
  Serial.println(btConnectTaskStarted ? "ON" : "OFF");
}

static void printBootInfo()
{
  Serial.println("=== ESP32 14-Pot RAW Sender ===");
  Serial.print("Firmware: ");
  Serial.println(FW_VERSION);
  Serial.print("Sender actual BT MAC: ");
  printMacBytes(esp_bt_dev_get_address());
  Serial.print("Receiver selected BT MAC: ");
  printMacBytes(receiverAddressReady ? receiverBtAddress : nullptr);
  Serial.println("Payload: P + 14 raw ADC values + CRC16; no angle processing");
  for (uint8_t index = 0; index < POT_COUNT; index++)
  {
    Serial.print("P");
    Serial.print(index);
    Serial.print("=GPIO");
    Serial.println(POT_PINS[index]);
  }
}

void setup()
{
  Serial.begin(115200);
  delay(300);
  configureAdcPins();
  SerialBT.begin(TX_BT_DEVICE_NAME, true);
  receiverAddressReady = selectReceiverAddress();
  printBootInfo();
  btConnectTaskStarted =
      (xTaskCreatePinnedToCore(bluetoothConnectTask,
                               "bt_connect",
                               4096,
                               nullptr,
                               1,
                               nullptr,
                               0) == pdPASS);
}

void loop()
{
  const uint32_t now = millis();
  if ((now - lastSendMs) >= SEND_PERIOD_MS)
  {
    lastSendMs = now;
    sampleAndSend();
    printRawAdcTelemetry();
  }
  if ((now - lastTelemetryMs) >= TELEMETRY_PERIOD_MS)
  {
    lastTelemetryMs = now;
    printTelemetry();
  }
  delay(1);
}
