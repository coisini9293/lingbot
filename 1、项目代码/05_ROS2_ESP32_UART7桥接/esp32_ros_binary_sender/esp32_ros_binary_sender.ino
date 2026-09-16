#include <Arduino.h>
#include "BluetoothSerial.h"

#if !defined(CONFIG_BT_ENABLED) || !defined(CONFIG_BLUEDROID_ENABLED)
#error Bluetooth is not enabled for this ESP32 target
#endif

BluetoothSerial SerialBT;

static constexpr char DEVICE_NAME[] = "ESP32_ROS_BINARY_TX";
static constexpr char FW_VERSION[] = "2026-07-31-ros-binary-tx-v3";
static constexpr uint32_t ROS_UART_BAUD = 115200;
static constexpr uint32_t CONNECT_RETRY_MS = 1000;
static constexpr uint32_t WRITE_RETRY_TIMEOUT_MS = 250;
static constexpr size_t FORWARD_CHUNK_SIZE = 64;

/*
 * Board identities measured with the Bluetooth MAC reader:
 *   sender   68:09:47:52:D9:5A
 *   receiver 68:09:47:52:D2:D6
 * Mutable because ESP32 Arduino core 3.2.0 connect() takes uint8_t *.
 */
static uint8_t receiverBtAddress[6] = {
  0x68, 0x09, 0x47, 0x52, 0xD2, 0xD6
};

#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

static uint32_t lastConnectTryMs = 0;
static uint32_t lastBlinkMs = 0;
static bool ledState = false;

static void discardPcInput()
{
  while (Serial.available() > 0)
  {
    (void)Serial.read();
  }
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

static size_t forwardAvailable(Stream &source, Print &destination)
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

  if (count > 0U)
  {
    return writeAll(destination, buffer, count);
  }
  return 0U;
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

  /* Never replay commands that accumulated while the radio link was down. */
  discardPcInput();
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

  /* UART0 is the ROS protocol port. Never print text to Serial in this sketch. */
  Serial.setRxBufferSize(2048);
  Serial.begin(ROS_UART_BAUD, SERIAL_8N1);
  Serial.setTimeout(0);

  SerialBT.setTimeout(0);
  if (!SerialBT.begin(DEVICE_NAME, true))
  {
    for (;;)
    {
      digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN));
      delay(100);
    }
  }

  (void)FW_VERSION;
  lastConnectTryMs = millis() - CONNECT_RETRY_MS;
}

void loop()
{
  ensureBluetoothConnected();
  const bool connected = SerialBT.connected();
  updateStatusLed(connected);

  if (connected)
  {
    /* Linux ROS -> UART0 -> Bluetooth -> receiver ESP32. */
    (void)forwardAvailable(Serial, SerialBT);

    /* STM32 state -> Bluetooth -> UART0 -> Linux ROS. */
    if (forwardAvailable(SerialBT, Serial) > 0U)
    {
      Serial.flush();
    }
  }
  else
  {
    discardPcInput();
  }

  delay(1);
}
