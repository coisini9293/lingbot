#include <Arduino.h>
#include <SCServo.h>

// Read-only diagnostic for the four-servo bus.
// This sketch never enables torque and never sends a movement command.

HLSCL hlscl;

static constexpr uint8_t SERVO_IDS[] = {1, 2, 3, 4};
static constexpr uint8_t SERVO_COUNT = sizeof(SERVO_IDS) / sizeof(SERVO_IDS[0]);
static constexpr int SERVO_RX_PIN = 18;
static constexpr int SERVO_TX_PIN = 17;
static constexpr uint32_t SERVO_BAUD = 1000000;
static constexpr uint32_t REPORT_INTERVAL_MS = 1000;

uint32_t lastReportMs = 0;

const char* errorText(uint8_t error)
{
  switch (error) {
    case 0:
      return "OK";
    case ERR_NO_REPLY:
      return "ERR_NO_REPLY";
    case ERR_CRC_CMP:
      return "ERR_CRC_CMP";
    case ERR_SLAVE_ID:
      return "ERR_SLAVE_ID";
    case ERR_BUFF_LEN:
      return "ERR_BUFF_LEN";
    default:
      return "ERR_UNKNOWN";
  }
}

void reportServo(uint8_t id)
{
  const int pingId = hlscl.Ping(id);
  const uint8_t pingError = hlscl.getLastError();

  if (pingError != 0 || pingId != id) {
    Serial.printf("[BUS] ID%u ping=FAIL returned=%d err=%u(%s)\n",
                  id,
                  pingId,
                  pingError,
                  errorText(pingError));
    return;
  }

  const int position = hlscl.ReadPos(id);
  const uint8_t positionError = hlscl.getLastError();
  if (positionError != 0) {
    Serial.printf("[BUS] ID%u ping=OK position=NA err=%u(%s)\n",
                  id,
                  positionError,
                  errorText(positionError));
    return;
  }

  const int voltage = hlscl.ReadVoltage(id);
  const uint8_t voltageError = hlscl.getLastError();

  const int mode = hlscl.readByte(id, HLSCL_MODE);
  const uint8_t modeError = hlscl.getLastError();

  Serial.printf("[BUS] ID%u ping=OK position=%d", id, position);
  if (modeError == 0) {
    Serial.printf(" mode=%d", mode);
  } else {
    Serial.printf(" mode=NA err=%u(%s)", modeError, errorText(modeError));
  }
  if (voltageError == 0) {
    Serial.printf(" voltage_raw=%d", voltage);
  } else {
    Serial.printf(" voltage=NA err=%u(%s)", voltageError, errorText(voltageError));
  }
  Serial.println();
}

void setup()
{
  Serial.begin(115200);
  delay(1000);

  Serial1.begin(SERVO_BAUD, SERIAL_8N1, SERVO_RX_PIN, SERVO_TX_PIN);
  hlscl.pSerial = &Serial1;
  delay(1000);

  Serial.println();
  Serial.println("=== HLSCL four-servo read-only bus diagnostic ===");
  Serial.printf("USB=115200, servo bus=%lu, RX=GPIO%d, TX=GPIO%d\n",
                static_cast<unsigned long>(SERVO_BAUD),
                SERVO_RX_PIN,
                SERVO_TX_PIN);
  Serial.println("No torque-enable or movement command is sent.");
}

void loop()
{
  const uint32_t now = millis();
  if (now - lastReportMs < REPORT_INTERVAL_MS) {
    delay(2);
    return;
  }
  lastReportMs = now;

  Serial.println("[BUS] ---- scan ID1-ID4 ----");
  for (uint8_t i = 0; i < SERVO_COUNT; ++i) {
    reportServo(SERVO_IDS[i]);
    delay(20);
  }
}
