#include <Arduino.h>
#include "BluetoothSerial.h"
#include "esp_bt_device.h"

#if !defined(CONFIG_BT_ENABLED) || !defined(CONFIG_BLUEDROID_ENABLED)
#error Bluetooth is not enabled for this ESP32 target
#endif

BluetoothSerial SerialBT;
HardwareSerial RosSerial(2);

static constexpr char DEVICE_NAME[] = "ESP32_ROS_BINARY_TX_TTL";
static constexpr char FW_VERSION[] = "2026-07-31-ros-binary-tx-ttl-v1";
static constexpr char EXPECTED_SENDER_MAC[] = "68:09:47:52:D9:5A";
static constexpr char EXPECTED_RECEIVER_MAC[] = "68:09:47:52:D2:D6";
static constexpr uint32_t ROS_UART_BAUD = 115200;
static constexpr int ROS_UART_RX_PIN = 16;
static constexpr int ROS_UART_TX_PIN = 17;
static constexpr uint32_t CONNECT_RETRY_MS = 1000;
static constexpr uint32_t WRITE_RETRY_TIMEOUT_MS = 250;
static constexpr uint32_t REPORT_PERIOD_MS = 1000;
static constexpr size_t FORWARD_CHUNK_SIZE = 64;

static uint8_t receiverBtAddress[6] = {
  0x68, 0x09, 0x47, 0x52, 0xD2, 0xD6
};

#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

static uint32_t lastConnectTryMs = 0;
static uint32_t lastBlinkMs = 0;
static uint32_t lastReportMs = 0;
static uint32_t rosToBtBytes = 0;
static uint32_t btToRosBytes = 0;
static uint32_t rosToBtDroppedBytes = 0;
static uint32_t btToRosDroppedBytes = 0;
static bool ledState = false;
static bool btWasConnected = false;

static void printMac(const uint8_t *mac)
{
  if (mac == nullptr)
  {
    Serial.print("unknown");
    return;
  }

  for (uint8_t index = 0; index < 6U; index++)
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
}

static void discardRosInput()
{
  while (RosSerial.available() > 0)
  {
    (void)RosSerial.read();
  }
}

static size_t writeAll(Print &destination, const uint8_t *buffer, size_t count)
{
  size_t totalWritten = 0;
  uint32_t lastProgressMs = millis();

  while (totalWritten < count)
  {
    const size_t written = destination.write(buffer + totalWritten, count - totalWritten);
    if (written > 0U)
    {
      totalWritten += written;
      lastProgressMs = millis();
      continue;
    }

    if ((millis() - lastProgressMs) >= WRITE_RETRY_TIMEOUT_MS)
    {
      break;
    }
    delay(1);
  }

  return totalWritten;
}

static size_t forwardAvailable(Stream &source, Print &destination, uint32_t &droppedBytes)
{
  uint8_t buffer[FORWARD_CHUNK_SIZE];
  size_t count = 0;

  while ((source.available() > 0) && (count < sizeof(buffer)))
  {
    const int value = source.read();
    if (value < 0)
    {
      break;
    }
    buffer[count++] = (uint8_t)value;
  }

  if (count == 0U)
  {
    return 0U;
  }

  const size_t written = writeAll(destination, buffer, count);
  droppedBytes += (uint32_t)(count - written);
  return written;
}

static void updateStatusLed(bool connected)
{
  const uint32_t now = millis();
  if (connected)
  {
    ledState = true;
  }
  else if ((now - lastBlinkMs) >= 250U)
  {
    lastBlinkMs = now;
    ledState = !ledState;
  }
  digitalWrite(LED_BUILTIN, ledState ? HIGH : LOW);
}

static void ensureBluetoothConnected()
{
  const uint32_t now = millis();
  if (SerialBT.connected())
  {
    return;
  }

  discardRosInput();
  if ((now - lastConnectTryMs) < CONNECT_RETRY_MS)
  {
    return;
  }

  lastConnectTryMs = now;
  (void)SerialBT.connect(receiverBtAddress);
}

void setup()
{
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  // UART0 is diagnostics only. ROS binary data uses UART2 on GPIO16/GPIO17.
  Serial.begin(115200);
  RosSerial.setRxBufferSize(2048);
  RosSerial.begin(ROS_UART_BAUD, SERIAL_8N1, ROS_UART_RX_PIN, ROS_UART_TX_PIN);
  RosSerial.setTimeout(0);

  SerialBT.setTimeout(0);
  if (!SerialBT.begin(DEVICE_NAME, true))
  {
    Serial.println("Bluetooth SPP start failed");
    for (;;)
    {
      digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN));
      delay(100);
    }
  }

  Serial.println();
  Serial.print("FW: ");
  Serial.println(FW_VERSION);
  Serial.print("Sender local MAC: ");
  printMac(esp_bt_dev_get_address());
  Serial.println();
  Serial.print("Expected sender MAC: ");
  Serial.println(EXPECTED_SENDER_MAC);
  Serial.print("Receiver MAC: ");
  Serial.println(EXPECTED_RECEIVER_MAC);
  Serial.println("ROS UART2 GPIO16 RX <- USB-TTL TXD");
  Serial.println("ROS UART2 GPIO17 TX -> USB-TTL RXD");
  Serial.println("USB-TTL GND <-> ESP32 GND; leave USB-TTL VCC disconnected");

  lastConnectTryMs = millis() - CONNECT_RETRY_MS;
}

void loop()
{
  ensureBluetoothConnected();
  const bool connected = SerialBT.connected();
  updateStatusLed(connected);

  if (connected)
  {
    rosToBtBytes += (uint32_t)forwardAvailable(RosSerial, SerialBT, rosToBtDroppedBytes);
    const size_t returnBytes = forwardAvailable(SerialBT, RosSerial, btToRosDroppedBytes);
    btToRosBytes += (uint32_t)returnBytes;
    if (returnBytes > 0U)
    {
      RosSerial.flush();
    }
  }
  else
  {
    discardRosInput();
  }

  if (!btWasConnected && connected)
  {
    Serial.println("[BT] Receiver connected");
  }
  else if (btWasConnected && !connected)
  {
    Serial.println("[BT] Receiver disconnected");
  }
  btWasConnected = connected;

  const uint32_t now = millis();
  if ((now - lastReportMs) >= REPORT_PERIOD_MS)
  {
    lastReportMs = now;
    Serial.printf(
      "BT=%s, ROS_TO_BT=%lu, BT_TO_ROS=%lu, ROS_DROP=%lu, RETURN_DROP=%lu\n",
      connected ? "ON" : "OFF",
      (unsigned long)rosToBtBytes,
      (unsigned long)btToRosBytes,
      (unsigned long)rosToBtDroppedBytes,
      (unsigned long)btToRosDroppedBytes);
  }

  delay(1);
}
