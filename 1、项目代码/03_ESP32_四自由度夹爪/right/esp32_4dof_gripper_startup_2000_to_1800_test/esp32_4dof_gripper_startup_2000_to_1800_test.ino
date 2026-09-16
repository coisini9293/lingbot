#include <Arduino.h>
#include <SCServo.h>

// One-shot write-path test for four HLSCL servos.
// Sequence after power-up:
//   1. Wait three seconds.
//   2. Command ID1-ID4 to the safe midpoint 2000.
//   3. Command ID1, ID2, ID3 and ID4 to 1800 one at a time.
//   4. Hold all four targets at 1800 without repeating the sequence.
//
// Level=0 prevents WritePosEx() from waiting for a write acknowledgement.
// This is intentional because the current servo return path reports no reply.
HLSCL hlscl(0, 0);

static constexpr uint8_t SERVO_IDS[] = {1, 2, 3, 4};
static constexpr uint8_t SERVO_COUNT = sizeof(SERVO_IDS) / sizeof(SERVO_IDS[0]);

static constexpr int SERVO_RX_PIN = 18;
static constexpr int SERVO_TX_PIN = 17;
static constexpr uint32_t SERVO_BAUD = 1000000;

static constexpr int MID_POSITION = 2000;
static constexpr int TEST_POSITION = 1800;
static constexpr uint16_t SERVO_SPEED = 60;
static constexpr uint8_t SERVO_ACC = 50;
static constexpr uint16_t SERVO_TORQUE = 100;

static constexpr uint32_t POWER_ON_DELAY_MS = 3000;
static constexpr uint32_t MIDPOINT_SETTLE_MS = 2500;
static constexpr uint32_t JOINT_STEP_DELAY_MS = 1500;

bool testFinished = false;

void commandServo(uint8_t id, int position)
{
  Serial.printf("[TEST] ID%u command position=%d speed=%u acc=%u torque=%u\n",
                id,
                position,
                SERVO_SPEED,
                SERVO_ACC,
                SERVO_TORQUE);

  hlscl.WritePosEx(id,
                   static_cast<int16_t>(position),
                   SERVO_SPEED,
                   SERVO_ACC,
                   SERVO_TORQUE);
}

void commandAllToMidpoint()
{
  Serial.println("[TEST] Step 1: command ID1-ID4 to midpoint 2000.");
  for (uint8_t i = 0; i < SERVO_COUNT; ++i) {
    commandServo(SERVO_IDS[i], MID_POSITION);
    delay(30);
  }
}

void commandEachJointToTestPosition()
{
  Serial.println("[TEST] Step 2: move each joint from 2000 to 1800.");
  for (uint8_t i = 0; i < SERVO_COUNT; ++i) {
    commandServo(SERVO_IDS[i], TEST_POSITION);
    Serial.printf("[TEST] ID%u should now be at target 1800.\n", SERVO_IDS[i]);
    delay(JOINT_STEP_DELAY_MS);
  }
}

void runStartupTest()
{
  Serial.println("[TEST] Starting in 3 seconds. Disconnect power immediately if motion is unsafe.");
  delay(POWER_ON_DELAY_MS);

  commandAllToMidpoint();
  delay(MIDPOINT_SETTLE_MS);

  commandEachJointToTestPosition();
  testFinished = true;

  Serial.println("[TEST] Complete. ID1-ID4 targets are all 1800; sequence will not repeat.");
}

void setup()
{
  Serial.begin(115200);
  delay(500);

  Serial1.begin(SERVO_BAUD, SERIAL_8N1, SERVO_RX_PIN, SERVO_TX_PIN);
  hlscl.pSerial = &Serial1;
  delay(500);

  Serial.println();
  Serial.println("=== Four-finger startup test: 2000 -> 1800 ===");
  Serial.printf("Servo bus: %lu baud, RX=GPIO%d, TX=GPIO%d\n",
                static_cast<unsigned long>(SERVO_BAUD),
                SERVO_RX_PIN,
                SERVO_TX_PIN);

  runStartupTest();
}

void loop()
{
  if (testFinished) {
    delay(1000);
  }
}
