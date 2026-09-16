#include <Arduino.h>

// Disconnect the servo adapter and servo power before this test.
// Connect GPIO17 directly to GPIO18 with one jumper wire.

static constexpr int UART_RX_PIN = 18;
static constexpr int UART_TX_PIN = 17;
static constexpr uint32_t UART_BAUD = 1000000;
static constexpr uint32_t TEST_INTERVAL_MS = 1000;

static const uint8_t TEST_PATTERN[] = {
  0xFF, 0xFF, 0x5A, 0xA5, 0x00, 0x11, 0x22, 0x33,
  0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xCC
};

uint32_t lastTestMs = 0;
uint32_t testCount = 0;

void clearUartRx()
{
  while (Serial1.available() > 0) {
    Serial1.read();
  }
}

void runLoopbackTest()
{
  uint8_t received[sizeof(TEST_PATTERN)] = {0};

  clearUartRx();
  Serial1.write(TEST_PATTERN, sizeof(TEST_PATTERN));
  Serial1.flush();

  const uint32_t deadline = millis() + 100;
  size_t receivedCount = 0;
  while (receivedCount < sizeof(received) &&
         static_cast<int32_t>(deadline - millis()) > 0) {
    if (Serial1.available() > 0) {
      received[receivedCount++] = static_cast<uint8_t>(Serial1.read());
    }
  }

  bool match = receivedCount == sizeof(TEST_PATTERN);
  if (match) {
    for (size_t i = 0; i < sizeof(TEST_PATTERN); ++i) {
      if (received[i] != TEST_PATTERN[i]) {
        match = false;
        break;
      }
    }
  }

  Serial.printf("[UART1] test=%lu result=%s bytes=%u/%u RX=GPIO%d TX=GPIO%d baud=%lu\n",
                static_cast<unsigned long>(++testCount),
                match ? "PASS" : "FAIL",
                static_cast<unsigned int>(receivedCount),
                static_cast<unsigned int>(sizeof(TEST_PATTERN)),
                UART_RX_PIN,
                UART_TX_PIN,
                static_cast<unsigned long>(UART_BAUD));

  if (!match && receivedCount > 0) {
    Serial.print("[UART1] received:");
    for (size_t i = 0; i < receivedCount; ++i) {
      Serial.printf(" %02X", received[i]);
    }
    Serial.println();
  }
}

void setup()
{
  Serial.begin(115200);
  delay(1000);

  Serial1.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
  delay(100);

  Serial.println();
  Serial.println("=== ESP32 servo UART1 loopback ===");
  Serial.println("Servo adapter must be disconnected. Jumper GPIO17 directly to GPIO18.");
}

void loop()
{
  const uint32_t now = millis();
  if (now - lastTestMs >= TEST_INTERVAL_MS) {
    lastTestMs = now;
    runLoopbackTest();
  }
  delay(2);
}
