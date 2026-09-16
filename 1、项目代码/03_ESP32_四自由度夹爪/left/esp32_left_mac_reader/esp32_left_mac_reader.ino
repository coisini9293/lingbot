#include <Arduino.h>
#include "BluetoothSerial.h"
#include "esp_bt_device.h"

#if !defined(CONFIG_BT_ENABLED) || !defined(CONFIG_BLUEDROID_ENABLED)
#error Bluetooth Classic is not enabled for the selected ESP32 board.
#endif

#if !defined(CONFIG_BT_SPP_ENABLED)
#error Bluetooth SPP is not available. Select a classic ESP32 Dev Module.
#endif

BluetoothSerial SerialBT;

static constexpr const char* BT_DEVICE_NAME = "ESP32_LEFT_MAC_READER";
static constexpr uint32_t USB_BAUD = 115200;
static constexpr uint32_t REPORT_INTERVAL_MS = 3000;

uint32_t lastReportMs = 0;

void printBluetoothMac()
{
  const uint8_t* mac = esp_bt_dev_get_address();

  if (mac == nullptr) {
    Serial.println("[MAC] Bluetooth address is not ready.");

    return;
  }

  Serial.printf("Bluetooth local MAC (use in peer program): "
                "%02X:%02X:%02X:%02X:%02X:%02X\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void setup()
{
  Serial.begin(USB_BAUD);
  delay(1000);

  Serial.println();
  Serial.println("=== ESP32 left-hand Bluetooth MAC reader ===");
  Serial.println("This sketch does not read potentiometers or command servos.");

  if (!SerialBT.begin(BT_DEVICE_NAME)) {
    Serial.println("[BT] Bluetooth Classic start failed.");
    return;
  }

  Serial.printf("[BT] Device name: %s\n", BT_DEVICE_NAME);
  printBluetoothMac();
  lastReportMs = millis();
}

void loop()
{
  const uint32_t now = millis();

  if ((now - lastReportMs) >= REPORT_INTERVAL_MS) {
    lastReportMs = now;
    printBluetoothMac();
  }

  delay(10);
}
