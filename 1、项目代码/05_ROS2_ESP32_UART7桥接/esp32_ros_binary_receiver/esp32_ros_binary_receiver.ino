#include <Arduino.h>
#include "BluetoothSerial.h"
#include "esp_bt_device.h"

#if !defined(CONFIG_BT_ENABLED) || !defined(CONFIG_BLUEDROID_ENABLED)
#error Bluetooth is not enabled for this ESP32 target
#endif

BluetoothSerial SerialBT;
HardwareSerial STM32Serial(2);

static constexpr char DEVICE_NAME[] = "ESP32_ROS_BINARY_RX";
static constexpr char FW_VERSION[] = "2026-07-31-ros-binary-rx-v4-pullup-diag";
static constexpr char EXPECTED_RECEIVER_MAC[] = "68:09:47:52:D2:D6";
static constexpr char EXPECTED_SENDER_MAC[] = "68:09:47:52:D9:5A";
static constexpr uint32_t STM32_UART_BAUD = 115200;
static constexpr int STM32_UART_RX_PIN = 16;
static constexpr int STM32_UART_TX_PIN = 17;
static constexpr uint32_t WRITE_RETRY_TIMEOUT_MS = 250;
static constexpr size_t FORWARD_CHUNK_SIZE = 64;
static constexpr uint32_t REPORT_PERIOD_MS = 1000;

static constexpr uint8_t ROS_MAGIC_0 = 0xAA;
static constexpr uint8_t ROS_MAGIC_1 = 0x55;
static constexpr uint8_t ROS_VERSION = 0x01;
static constexpr uint8_t ROS_MSG_DISABLE = 0x03;
static constexpr uint8_t ROS_MSG_STATE = 0x11;
static constexpr uint16_t ROS_MAX_PAYLOAD_SIZE = 224;
static constexpr uint16_t ROS_MAX_FRAME_SIZE = 234;

#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

static bool btWasConnected = false;
static uint16_t localSequence = 0;
static uint32_t lastReportMs = 0;
static uint32_t pcToStm32Bytes = 0;
static uint32_t stm32ToPcBytes = 0;
static uint32_t pcToStm32DroppedBytes = 0;
static uint32_t stm32ToPcDroppedBytes = 0;
static uint8_t stm32MonitorFrame[ROS_MAX_FRAME_SIZE];
static uint16_t stm32MonitorLength = 0;
static uint16_t stm32MonitorExpectedLength = 0;
static uint32_t stm32MagicCount = 0;
static uint32_t stm32ValidFrameCount = 0;
static uint32_t stm32StateFrameCount = 0;
static uint32_t stm32CrcErrorCount = 0;
static uint32_t stm32HeaderErrorCount = 0;
static uint32_t stm32NoiseByteCount = 0;
static uint8_t stm32LastValidType = 0;
static uint16_t stm32LastValidPayloadLength = 0;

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

static uint16_t crc16Ccitt(const uint8_t *data, size_t length)
{
  uint16_t crc = 0xFFFFU;

  for (size_t index = 0; index < length; index++)
  {
    crc ^= (uint16_t)data[index] << 8;
    for (uint8_t bit = 0; bit < 8U; bit++)
    {
      crc = (crc & 0x8000U) != 0U
              ? (uint16_t)((crc << 1) ^ 0x1021U)
              : (uint16_t)(crc << 1);
    }
  }
  return crc;
}

static void resetStm32MonitorFrame()
{
  stm32MonitorLength = 0;
  stm32MonitorExpectedLength = 0;
}

static void observeStm32Byte(uint8_t byte)
{
  if (stm32MonitorLength == 0U)
  {
    if (byte == ROS_MAGIC_0)
    {
      stm32MonitorFrame[stm32MonitorLength++] = byte;
    }
    else
    {
      stm32NoiseByteCount++;
    }
    return;
  }

  if (stm32MonitorLength == 1U)
  {
    if (byte == ROS_MAGIC_1)
    {
      stm32MonitorFrame[stm32MonitorLength++] = byte;
      stm32MagicCount++;
    }
    else if (byte == ROS_MAGIC_0)
    {
      stm32NoiseByteCount++;
      stm32MonitorFrame[0] = byte;
    }
    else
    {
      stm32NoiseByteCount += 2U;
      resetStm32MonitorFrame();
    }
    return;
  }

  if (stm32MonitorLength >= ROS_MAX_FRAME_SIZE)
  {
    stm32HeaderErrorCount++;
    resetStm32MonitorFrame();
    return;
  }

  stm32MonitorFrame[stm32MonitorLength++] = byte;

  if (stm32MonitorLength == 8U)
  {
    const uint16_t payloadLength =
      (uint16_t)stm32MonitorFrame[6] |
      ((uint16_t)stm32MonitorFrame[7] << 8);
    if ((stm32MonitorFrame[2] != ROS_VERSION) ||
        (payloadLength > ROS_MAX_PAYLOAD_SIZE))
    {
      stm32HeaderErrorCount++;
      resetStm32MonitorFrame();
      return;
    }
    stm32MonitorExpectedLength = (uint16_t)(10U + payloadLength);
  }

  if ((stm32MonitorExpectedLength > 0U) &&
      (stm32MonitorLength == stm32MonitorExpectedLength))
  {
    const uint16_t payloadLength =
      (uint16_t)stm32MonitorFrame[6] |
      ((uint16_t)stm32MonitorFrame[7] << 8);
    const uint16_t receivedCrc =
      (uint16_t)stm32MonitorFrame[8U + payloadLength] |
      ((uint16_t)stm32MonitorFrame[9U + payloadLength] << 8);
    const uint16_t calculatedCrc =
      crc16Ccitt(&stm32MonitorFrame[2], (size_t)(6U + payloadLength));

    if (receivedCrc == calculatedCrc)
    {
      stm32ValidFrameCount++;
      stm32LastValidType = stm32MonitorFrame[3];
      stm32LastValidPayloadLength = payloadLength;
      if (stm32LastValidType == ROS_MSG_STATE)
      {
        stm32StateFrameCount++;
      }
    }
    else
    {
      stm32CrcErrorCount++;
    }
    resetStm32MonitorFrame();
  }
}

static void sendDisableToStm32()
{
  uint8_t frame[10];

  frame[0] = ROS_MAGIC_0;
  frame[1] = ROS_MAGIC_1;
  frame[2] = ROS_VERSION;
  frame[3] = ROS_MSG_DISABLE;
  frame[4] = (uint8_t)(localSequence & 0xFFU);
  frame[5] = (uint8_t)(localSequence >> 8);
  frame[6] = 0U;
  frame[7] = 0U;
  localSequence++;

  const uint16_t crc = crc16Ccitt(&frame[2], 6U);
  frame[8] = (uint8_t)(crc & 0xFFU);
  frame[9] = (uint8_t)(crc >> 8);
  STM32Serial.write(frame, sizeof(frame));
  STM32Serial.flush();
}

static size_t writeAll(Print &destination, const uint8_t *buffer, size_t count)
{
  size_t totalWritten = 0;
  uint32_t lastProgressMs = millis();

  while (totalWritten < count)
  {
    const size_t written = destination.write(buffer + totalWritten,
                                             count - totalWritten);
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

static size_t forwardAvailable(Stream &source, Print &destination,
                               uint32_t &droppedBytes,
                               void (*observer)(uint8_t) = nullptr)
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
    if (observer != nullptr)
    {
      observer((uint8_t)value);
    }
  }

  if (count > 0U)
  {
    const size_t written = writeAll(destination, buffer, count);
    droppedBytes += (uint32_t)(count - written);
    return written;
  }
  return 0U;
}

static void discardStm32Input()
{
  while (STM32Serial.available() > 0)
  {
    (void)STM32Serial.read();
  }
}

void setup()
{
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  /* UART0 is diagnostics only on the receiver board. */
  Serial.begin(115200);
  STM32Serial.setRxBufferSize(2048);
  STM32Serial.begin(STM32_UART_BAUD, SERIAL_8N1,
                    STM32_UART_RX_PIN, STM32_UART_TX_PIN);
  // UART idle is high. Keep RX from floating and generating phantom bytes
  // while the STM32 is powered off, disconnected, or being reset.
  pinMode(STM32_UART_RX_PIN, INPUT_PULLUP);
  STM32Serial.setTimeout(0);
  SerialBT.setTimeout(0);

  if (!SerialBT.begin(DEVICE_NAME, false))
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
  Serial.print("Receiver local MAC: ");
  printMac(esp_bt_dev_get_address());
  Serial.println();
  Serial.print("Expected receiver MAC: ");
  Serial.println(EXPECTED_RECEIVER_MAC);
  Serial.print("Expected sender MAC: ");
  Serial.println(EXPECTED_SENDER_MAC);
  Serial.println("UART2 GPIO17 TX -> STM32 PE7 UART7_RX");
  Serial.println("UART2 GPIO16 RX <- STM32 PE8 UART7_TX");
  Serial.println("STM32 protocol monitor: VALID/STATE/CRC/HDR/NOISE enabled");
}

void loop()
{
  const bool connected = SerialBT.hasClient();
  digitalWrite(LED_BUILTIN, connected ? HIGH : LOW);

  if (connected)
  {
    const size_t pcBytes = forwardAvailable(SerialBT, STM32Serial,
                                            pcToStm32DroppedBytes);
    pcToStm32Bytes += (uint32_t)pcBytes;
    if (pcBytes > 0U)
    {
      STM32Serial.flush();
    }
    stm32ToPcBytes += (uint32_t)forwardAvailable(
      STM32Serial, SerialBT, stm32ToPcDroppedBytes, observeStm32Byte);
  }
  else
  {
    /* Do not replay old state frames after a later Bluetooth reconnect. */
    discardStm32Input();
  }

  if (btWasConnected && !connected)
  {
    sendDisableToStm32();
    Serial.println("[SAFE] Bluetooth lost: DISABLE sent to STM32");
  }
  if (!btWasConnected && connected)
  {
    Serial.println("[BT] Sender connected");
  }
  btWasConnected = connected;

  const uint32_t now = millis();
  if ((now - lastReportMs) >= REPORT_PERIOD_MS)
  {
    lastReportMs = now;
    Serial.printf("BT=%s, PC=%lu, STM=%lu, DROP=%lu/%lu, MAGIC=%lu, VALID=%lu, STATE=%lu, CRC=%lu, HDR=%lu, NOISE=%lu, LAST=0x%02X/%u\n",
                  connected ? "ON" : "OFF",
                  (unsigned long)pcToStm32Bytes,
                  (unsigned long)stm32ToPcBytes,
                  (unsigned long)pcToStm32DroppedBytes,
                  (unsigned long)stm32ToPcDroppedBytes,
                  (unsigned long)stm32MagicCount,
                  (unsigned long)stm32ValidFrameCount,
                  (unsigned long)stm32StateFrameCount,
                  (unsigned long)stm32CrcErrorCount,
                  (unsigned long)stm32HeaderErrorCount,
                  (unsigned long)stm32NoiseByteCount,
                  (unsigned int)stm32LastValidType,
                  (unsigned int)stm32LastValidPayloadLength);
  }

  delay(1);
}
