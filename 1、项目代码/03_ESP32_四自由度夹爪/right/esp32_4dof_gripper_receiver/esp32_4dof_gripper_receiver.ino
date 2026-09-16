#include <Arduino.h>
#include "BluetoothSerial.h"
#include <SCServo.h>

BluetoothSerial SerialBT;
HLSCL hlscl;

const char* BT_DEVICE_NAME = "ESP32_POT_SERVO_RX";
const char* BT_PIN = "1234";

enum class RunMode : uint8_t { Teleop = 0, Policy = 1 };
RunMode runMode = RunMode::Teleop;

const byte SERVO_IDS[] = {1, 2, 3, 4};
const byte SERVO_COUNT = sizeof(SERVO_IDS) / sizeof(SERVO_IDS[0]);

const int SERVO_RX_PIN = 18;
const int SERVO_TX_PIN = 17;
const unsigned long SERVO_BAUD = 1000000;

const int ADC_MIN_VALUE = 0;
const int ADC_MAX_VALUE = 4095;
const int SERVO_MIN_POSITION = 0;
const int SERVO_MAX_POSITION = 4095;
const int SERVO_INIT_POSITION = 2000;
const int SERVO_SPEED = 60;
const int SERVO_ACC = 50;
const int SERVO_TORQUE = 100;
const int SERVO_DEADBAND = 3;

const unsigned long POSITION_PRINT_INTERVAL_MS = 1000;
const unsigned long PACKET_TIMEOUT_MS = 1000;
String btLineBuffer;
String usbLineBuffer;

int targetPositions[SERVO_COUNT] = {
  SERVO_INIT_POSITION,
  SERVO_INIT_POSITION,
  SERVO_INIT_POSITION,
  SERVO_INIT_POSITION
};

int lastWrittenPositions[SERVO_COUNT] = {-1, -1, -1, -1};
int startupServoPositions[SERVO_COUNT] = {0, 0, 0, 0};
int startupPotValues[SERVO_COUNT] = {0, 0, 0, 0};
unsigned long lastPacketMs = 0;
unsigned long lastPositionPrintMs = 0;
bool lastBtConnected = false;
bool timeoutPrinted = false;
bool servoBusReady = false;
bool potBaselineCaptured = false;
bool busBlockedPrinted = false;
bool recaptureServoPositions = false;

int clampInt(int value, int minValue, int maxValue)
{
  if (value < minValue) return minValue;
  if (value > maxValue) return maxValue;
  return value;
}

int rawToServoPosition(byte index, int raw)
{
  raw = clampInt(raw, ADC_MIN_VALUE, ADC_MAX_VALUE);
  int delta = raw - startupPotValues[index];
  if (index == 3) {
    delta = -delta;
  }

  return clampInt(startupServoPositions[index] + delta,
                  SERVO_MIN_POSITION,
                  SERVO_MAX_POSITION);
}

const char* scsErrorText(byte error)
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

bool parsePotPacket(const String& line, int rawValues[SERVO_COUNT])
{
  String packet = line;
  int start = packet.indexOf("POT,");
  if (start >= 0) {
    packet = packet.substring(start);
  }

  char header[8] = {0};
  unsigned long seq = 0;
  int raw1 = 0;
  int raw2 = 0;
  int raw3 = 0;
  int raw4 = 0;

  int matched = sscanf(packet.c_str(),
                       "%7[^,],%lu,%d,%d,%d,%d",
                       header,
                       &seq,
                       &raw1,
                       &raw2,
                       &raw3,
                       &raw4);

  if (matched != 6 || strcmp(header, "POT") != 0) {
    return false;
  }

  rawValues[0] = clampInt(raw1, ADC_MIN_VALUE, ADC_MAX_VALUE);
  rawValues[1] = clampInt(raw2, ADC_MIN_VALUE, ADC_MAX_VALUE);
  rawValues[2] = clampInt(raw3, ADC_MIN_VALUE, ADC_MAX_VALUE);
  rawValues[3] = clampInt(raw4, ADC_MIN_VALUE, ADC_MAX_VALUE);
  return true;
}

bool writeServo(byte index, int position)
{
  if (!servoBusReady) {
    return false;
  }

  byte id = SERVO_IDS[index];
  position = clampInt(position, SERVO_MIN_POSITION, SERVO_MAX_POSITION);

  hlscl.WritePosEx(id, position, SERVO_SPEED, SERVO_ACC, SERVO_TORQUE);
  byte error = hlscl.getLastError();
  if (error != 0) {
    servoBusReady = false;
    Serial.printf("[SAFE] ID%u write acknowledgement failed: %u(%s). Motion blocked until reboot.\n",
                  id,
                  error,
                  scsErrorText(error));
    return false;
  }

  lastWrittenPositions[index] = position;
  targetPositions[index] = position;
  delay(2);
  return true;
}

void printServoPositionInfo(const char* tag)
{
  if (!servoBusReady) {
    return;
  }

  Serial.printf("[%s-POS]", tag);

  for (byte i = 0; i < SERVO_COUNT; i++) {
    byte id = SERVO_IDS[i];
    int readPosition = hlscl.ReadPos(id);
    byte error = hlscl.getLastError();

    if (error == 0) {
      Serial.printf(" ID%u target=%d read=%d", id, targetPositions[i], readPosition);
    } else {
      Serial.printf(" ID%u target=%d read=NA err=%u(%s)",
                    id,
                    targetPositions[i],
                    error,
                    scsErrorText(error));
      servoBusReady = false;
    }

    delay(10);
  }

  Serial.println();
}

bool verifyServoBusAndCapturePositions()
{
  bool allReady = true;
  Serial.println("[BUS] Read-only startup check. No movement command is sent.");

  for (byte i = 0; i < SERVO_COUNT; i++) {
    const byte id = SERVO_IDS[i];
    const int pingId = hlscl.Ping(id);
    const byte pingError = hlscl.getLastError();
    if (pingError != 0 || pingId != id) {
      Serial.printf("[BUS] ID%u ping failed: returned=%d err=%u(%s)\n",
                    id,
                    pingId,
                    pingError,
                    scsErrorText(pingError));
      allReady = false;
      continue;
    }

    const int position = hlscl.ReadPos(id);
    const byte positionError = hlscl.getLastError();
    if (positionError != 0 || position < SERVO_MIN_POSITION || position > SERVO_MAX_POSITION) {
      Serial.printf("[BUS] ID%u position read failed: value=%d err=%u(%s)\n",
                    id,
                    position,
                    positionError,
                    scsErrorText(positionError));
      allReady = false;
      continue;
    }

    const int mode = hlscl.readByte(id, HLSCL_MODE);
    const byte modeError = hlscl.getLastError();
    if (modeError != 0 || mode != 0) {
      Serial.printf("[BUS] ID%u is not confirmed in position mode: mode=%d err=%u(%s)\n",
                    id,
                    mode,
                    modeError,
                    scsErrorText(modeError));
      allReady = false;
      continue;
    }

    startupServoPositions[i] = position;
    targetPositions[i] = position;
    lastWrittenPositions[i] = position;
    Serial.printf("[BUS] ID%u ready, mode=0, startup position=%d\n", id, position);
  }

  if (!allReady) {
    Serial.println("[SAFE] Servo bus check failed. All movement commands are blocked.");
  } else {
    Serial.println("[BUS] ID1-ID4 feedback passed. Waiting for first potentiometer baseline.");
  }
  return allReady;
}

bool moveServosToSafeMidpoint()
{
  Serial.printf("[INIT] Feedback passed. Moving ID1-ID4 to safe midpoint %d.\n",
                SERVO_INIT_POSITION);

  for (byte i = 0; i < SERVO_COUNT; i++) {
    if (!writeServo(i, SERVO_INIT_POSITION)) {
      return false;
    }
    delay(20);
  }

  delay(1500);
  for (byte i = 0; i < SERVO_COUNT; i++) {
    const byte id = SERVO_IDS[i];
    const int position = hlscl.ReadPos(id);
    const byte error = hlscl.getLastError();
    if (error != 0 || position < SERVO_MIN_POSITION || position > SERVO_MAX_POSITION) {
      Serial.printf("[SAFE] ID%u midpoint verification failed: value=%d err=%u(%s)\n",
                    id,
                    position,
                    error,
                    scsErrorText(error));
      return false;
    }

    startupServoPositions[i] = position;
    targetPositions[i] = position;
    lastWrittenPositions[i] = position;
    Serial.printf("[INIT] ID%u midpoint feedback=%d\n", id, position);
  }

  Serial.println("[INIT] Safe midpoint completed. Waiting for first potentiometer baseline.");
  return true;
}

void handlePotData(const int rawValues[SERVO_COUNT], const char* source)
{
  lastPacketMs = millis();
  timeoutPrinted = false;

  if (!servoBusReady) {
    if (!busBlockedPrinted) {
      Serial.println("[SAFE] Potentiometer packet received, but servo feedback is not ready. Command ignored.");
      busBlockedPrinted = true;
    }
    return;
  }

  if (!potBaselineCaptured) {
    if (recaptureServoPositions) {
      servoBusReady = verifyServoBusAndCapturePositions();
      recaptureServoPositions = false;
      if (!servoBusReady) {
        return;
      }
    }

    for (byte i = 0; i < SERVO_COUNT; i++) {
      startupPotValues[i] = rawValues[i];
    }
    potBaselineCaptured = true;
    Serial.printf("[%s-ZERO] pot=%d,%d,%d,%d servo=%d,%d,%d,%d; no movement\n",
                  source,
                  startupPotValues[0],
                  startupPotValues[1],
                  startupPotValues[2],
                  startupPotValues[3],
                  startupServoPositions[0],
                  startupServoPositions[1],
                  startupServoPositions[2],
                  startupServoPositions[3]);
    return;
  }

  bool wroteAnyServo = false;

  for (byte i = 0; i < SERVO_COUNT; i++) {
    int position = rawToServoPosition(i, rawValues[i]);

    if (lastWrittenPositions[i] < 0 ||
        abs(position - lastWrittenPositions[i]) > SERVO_DEADBAND) {
      if (!writeServo(i, position)) {
        break;
      }
      wroteAnyServo = true;
    }
  }

  if (wroteAnyServo) {
    Serial.printf("[%s->SERVO] raw=%d,%d,%d,%d target ID1=%d ID2=%d ID3=%d ID4=%d\n",
                  source,
                  rawValues[0],
                  rawValues[1],
                  rawValues[2],
                  rawValues[3],
                  targetPositions[0],
                  targetPositions[1],
                  targetPositions[2],
                  targetPositions[3]);
  }
}

bool parseActHandPacket(const String& line, int servoValues[SERVO_COUNT])
{
  unsigned long seq = 0;
  int s1 = 0;
  int s2 = 0;
  int s3 = 0;
  int s4 = 0;
  const int matched = sscanf(line.c_str(),
                             "ACT,HAND,%lu,%d,%d,%d,%d",
                             &seq,
                             &s1,
                             &s2,
                             &s3,
                             &s4);
  if (matched != 5) {
    return false;
  }

  servoValues[0] = clampInt(s1, SERVO_MIN_POSITION, SERVO_MAX_POSITION);
  servoValues[1] = clampInt(s2, SERVO_MIN_POSITION, SERVO_MAX_POSITION);
  servoValues[2] = clampInt(s3, SERVO_MIN_POSITION, SERVO_MAX_POSITION);
  servoValues[3] = clampInt(s4, SERVO_MIN_POSITION, SERVO_MAX_POSITION);
  return true;
}

void handleAbsoluteServos(const int servoValues[SERVO_COUNT], const char* source)
{
  lastPacketMs = millis();
  timeoutPrinted = false;
  if (!servoBusReady) {
    Serial.println("[SAFE] ACT,HAND ignored: servo bus not ready");
    return;
  }
  bool wrote = false;
  for (byte i = 0; i < SERVO_COUNT; i++) {
    int position = servoValues[i];
    targetPositions[i] = position;
    if (lastWrittenPositions[i] < 0 ||
        abs(position - lastWrittenPositions[i]) > SERVO_DEADBAND) {
      if (!writeServo(i, position)) {
        break;
      }
      wrote = true;
    }
  }
  if (wrote) {
    Serial.printf("[%s->ABS] ID1=%d ID2=%d ID3=%d ID4=%d\n",
                  source,
                  targetPositions[0],
                  targetPositions[1],
                  targetPositions[2],
                  targetPositions[3]);
  }
}

void printHandStateServo()
{
  Serial.printf("STATE,HAND_SERVO,%d,%d,%d,%d\n",
                targetPositions[0],
                targetPositions[1],
                targetPositions[2],
                targetPositions[3]);
}

void handleLine(const String& line, const char* source)
{
  if (line == "MODE,TELEOP") {
    runMode = RunMode::Teleop;
    Serial.println("MODE,TELEOP");
    return;
  }
  if (line == "MODE,POLICY") {
    runMode = RunMode::Policy;
    potBaselineCaptured = true;
    Serial.println("MODE,POLICY");
    return;
  }
  if (line == "MODE?") {
    Serial.println(runMode == RunMode::Policy ? "MODE,POLICY" : "MODE,TELEOP");
    return;
  }
  if (line == "STATE?") {
    printHandStateServo();
    return;
  }
  if (line == "ESTOP") {
    for (byte i = 0; i < SERVO_COUNT; i++) {
      writeServo(i, targetPositions[i]);
    }
    Serial.println("ESTOP,OK");
    return;
  }

  int actValues[SERVO_COUNT] = {0, 0, 0, 0};
  if (parseActHandPacket(line, actValues)) {
    if (runMode != RunMode::Policy) {
      Serial.println("[USB] ACT,HAND ignored (not POLICY)");
      return;
    }
    handleAbsoluteServos(actValues, source);
    return;
  }

  int rawValues[SERVO_COUNT] = {0, 0, 0, 0};
  if (parsePotPacket(line, rawValues)) {
    if (runMode == RunMode::Policy) {
      return;
    }
    handlePotData(rawValues, source);
    return;
  }

  Serial.print("[");
  Serial.print(source);
  Serial.print("] unknown: ");
  Serial.println(line);
}

void pollLineStream(Stream& stream, String& buffer, const char* source)
{
  while (stream.available()) {
    int value = stream.read();
    if (value < 0) {
      return;
    }

    char c = (char)value;
    if (c == '\n') {
      buffer.trim();
      if (buffer.length() > 0) {
        handleLine(buffer, source);
      }
      buffer = "";
    } else if (c != '\r') {
      buffer += c;
      if (buffer.length() > 120) {
        buffer = "";
        Serial.print("[RX ");
        Serial.print(source);
        Serial.println("] Line too long, cleared.");
      }
    }
  }
}

void printBtConnectionState()
{
  bool connected = SerialBT.hasClient();
  if (connected != lastBtConnected) {
    Serial.println(connected ? "[BT] Sender connected." : "[BT] Sender disconnected.");
    lastBtConnected = connected;
  }
}

void setup()
{
  Serial.begin(115200);
  delay(1000);

  Serial.println();
  Serial.println("=== ESP32-S3 Bluetooth Teleoperation Servo Receiver ===");
  Serial.printf("[SERVO] Serial1 baud=%lu RX=GPIO%d TX=GPIO%d\n",
                SERVO_BAUD,
                SERVO_RX_PIN,
                SERVO_TX_PIN);
  Serial.printf("[SERVO] position range=%d-%d safe midpoint=%d speed=%d acc=%d torque=%d\n",
                SERVO_MIN_POSITION,
                SERVO_MAX_POSITION,
                SERVO_INIT_POSITION,
                SERVO_SPEED,
                SERVO_ACC,
                SERVO_TORQUE);
  Serial.println("[MAP] After feedback checks, ID1-ID4 return to absolute safe midpoint 2000.");
  Serial.println("[MAP] The first pot frame is the relative zero reference; ID4 direction is reversed.");

  Serial1.begin(SERVO_BAUD, SERIAL_8N1, SERVO_RX_PIN, SERVO_TX_PIN);
  hlscl.pSerial = &Serial1;
  delay(1000);

  servoBusReady = verifyServoBusAndCapturePositions();
  if (servoBusReady) {
    servoBusReady = moveServosToSafeMidpoint();
  }

  if (!SerialBT.begin(BT_DEVICE_NAME)) {
    Serial.println("[BT] Bluetooth start failed.");
    while (true) {
      delay(1000);
    }
  }

  SerialBT.setPin(BT_PIN, strlen(BT_PIN));
  Serial.printf("[BT] Device name: %s PIN=%s\n", BT_DEVICE_NAME, BT_PIN);
  Serial.println("[BT] Waiting for sender packet: POT,seq,raw1,raw2,raw3,raw4");
  Serial.println("[USB] MODE,TELEOP|POLICY | ACT,HAND,seq,s1,s2,s3,s4 | STATE? | ESTOP");
  Serial.println("[USB] POT packet still works in TELEOP for testing.");
}

void loop()
{
  unsigned long now = millis();

  printBtConnectionState();
  pollLineStream(SerialBT, btLineBuffer, "BT");
  pollLineStream(Serial, usbLineBuffer, "USB");

  if (now - lastPositionPrintMs >= POSITION_PRINT_INTERVAL_MS) {
    lastPositionPrintMs = now;
    printServoPositionInfo("LIVE");
  }

  if (lastPacketMs != 0 &&
      !timeoutPrinted &&
      now - lastPacketMs > PACKET_TIMEOUT_MS) {
    Serial.println("[SAFE] No packet for 1000ms. Holding position; next packet only rebuilds zero reference.");
    timeoutPrinted = true;
    potBaselineCaptured = false;
    recaptureServoPositions = true;
  }

  delay(2);
}
