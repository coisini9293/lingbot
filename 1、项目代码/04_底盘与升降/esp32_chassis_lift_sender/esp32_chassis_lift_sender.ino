#include <Arduino.h>
#include "BluetoothSerial.h"

BluetoothSerial SerialBT;

static constexpr const char *SENDER_LOCAL_MAC = "90:38:0C:A2:61:DE";
static constexpr const char *RECEIVER_BT_MAC = "A0:A3:B3:2E:8B:C2";
static constexpr const char *TX_BT_DEVICE_NAME = "ESP32_CHASSIS_LIFT_TX";
static constexpr const char *BT_PIN = "1234";

// Chassis joystick:
//   VRX -> GPIO34, VRY -> GPIO35, SW -> GPIO32 to GND
// Lift joystick:
//   VRX -> GPIO36, SW -> GPIO33 to GND
// Both joysticks: VCC -> 3V3, GND -> GND
static constexpr int CHASSIS_X_PIN = 34;
static constexpr int CHASSIS_Y_PIN = 35;
static constexpr int CHASSIS_SW_PIN = 32;
static constexpr int LIFT_X_PIN = 36;
static constexpr int LIFT_SW_PIN = 33;

static constexpr int ADC_MAX_VALUE = 4095;
static constexpr int ADC_CENTER = 2048;
static constexpr int ADC_DEADZONE = 450;
static constexpr int CHASSIS_X_SIGN = 1;
static constexpr int CHASSIS_Y_SIGN = 1;
static constexpr int LIFT_X_SIGN = 1;
static constexpr uint32_t SEND_INTERVAL_MS = 50;
static constexpr uint32_t CONNECT_RETRY_MS = 3000;

uint32_t lastSendMs = 0;
uint32_t lastConnectTryMs = 0;
uint32_t packetSeq = 0;
bool lastConnected = false;

String appendName(String text, const char *name)
{
    if (text.length() > 0)
    {
        text += "+";
    }
    text += name;
    return text;
}

String directionText(int x, int y)
{
    const bool forward = x > ADC_CENTER + ADC_DEADZONE;
    const bool backward = x < ADC_CENTER - ADC_DEADZONE;
    const bool left = y < ADC_CENTER - ADC_DEADZONE;
    const bool right = y > ADC_CENTER + ADC_DEADZONE;

    String text;

    if (forward && !backward)
    {
        text = appendName(text, "FORWARD");
    }
    if (backward && !forward)
    {
        text = appendName(text, "BACKWARD");
    }
    if (left && !right)
    {
        text = appendName(text, "LEFT");
    }
    if (right && !left)
    {
        text = appendName(text, "RIGHT");
    }

    if (text.length() == 0)
    {
        text = "STOP";
    }

    return text;
}

bool parseMacAddress(const char *text, uint8_t mac[6])
{
    int values[6];
    const int matched = sscanf(text,
                               "%x:%x:%x:%x:%x:%x",
                               &values[0],
                               &values[1],
                               &values[2],
                               &values[3],
                               &values[4],
                               &values[5]);

    if (matched != 6)
    {
        return false;
    }

    for (int i = 0; i < 6; i++)
    {
        if (values[i] < 0 || values[i] > 255)
        {
            return false;
        }
        mac[i] = static_cast<uint8_t>(values[i]);
    }

    return true;
}

int normalizeAxis(int raw)
{
    const int centered = raw - ADC_CENTER;

    if (abs(centered) < ADC_DEADZONE)
    {
        return 0;
    }

    if (centered > 0)
    {
        return constrain(map(centered,
                             ADC_DEADZONE,
                             ADC_MAX_VALUE - ADC_CENTER,
                             0,
                             100),
                         0,
                         100);
    }

    return constrain(map(centered,
                         -ADC_DEADZONE,
                         -ADC_CENTER,
                         0,
                         -100),
                     -100,
                     0);
}

void connectToReceiver()
{
    if (SerialBT.connected())
    {
        return;
    }

    uint8_t receiverMac[6];
    if (!parseMacAddress(RECEIVER_BT_MAC, receiverMac))
    {
        Serial.println("[BT] Invalid receiver MAC.");
        return;
    }

    Serial.println("[BT] Connecting to receiver...");
    const bool ok = SerialBT.connect(receiverMac);
    Serial.println(ok ? "[BT] Connect request sent." : "[BT] Connect request failed.");
}

void printConnectionState()
{
    const bool connected = SerialBT.connected();
    if (connected != lastConnected)
    {
        Serial.println(connected ? "[BT] Receiver connected." : "[BT] Receiver disconnected.");
        lastConnected = connected;
    }
}

void setup()
{
    Serial.begin(115200);
    delay(1000);

    pinMode(CHASSIS_SW_PIN, INPUT_PULLUP);
    pinMode(LIFT_SW_PIN, INPUT_PULLUP);
    analogReadResolution(12);
    analogSetPinAttenuation(CHASSIS_X_PIN, ADC_11db);
    analogSetPinAttenuation(CHASSIS_Y_PIN, ADC_11db);
    analogSetPinAttenuation(LIFT_X_PIN, ADC_11db);

    Serial.println();
    Serial.println("=== ESP32 Two-Joystick Chassis/Lift Sender ===");
    Serial.println("BT packet: JOY,seq,dir,rawX,rawY,normX,normY,SW,liftRawX,liftNormX,liftSW");
    Serial.println("Chassis pins: VRX=34, VRY=35, SW=32");
    Serial.println("Lift pins: VRX=36, SW=33");

    if (!SerialBT.begin(TX_BT_DEVICE_NAME, true))
    {
        Serial.println("[BT] Bluetooth master start failed.");
        while (true)
        {
            delay(1000);
        }
    }
    SerialBT.setPin(BT_PIN, strlen(BT_PIN));

    connectToReceiver();
}

void loop()
{
    printConnectionState();

    if (!SerialBT.connected())
    {
        const uint32_t now = millis();
        if (now - lastConnectTryMs >= CONNECT_RETRY_MS)
        {
            lastConnectTryMs = now;
            connectToReceiver();
        }
    }

    const uint32_t now = millis();
    if (now - lastSendMs < SEND_INTERVAL_MS)
    {
        delay(5);
        return;
    }
    lastSendMs = now;

    const int rawX = analogRead(CHASSIS_X_PIN);
    const int rawY = analogRead(CHASSIS_Y_PIN);
    const int liftRawX = analogRead(LIFT_X_PIN);
    int normX = CHASSIS_X_SIGN * normalizeAxis(rawX);
    int normY = CHASSIS_Y_SIGN * normalizeAxis(rawY);
    int liftNormX = LIFT_X_SIGN * normalizeAxis(liftRawX);
    normX = constrain(normX, -100, 100);
    normY = constrain(normY, -100, 100);
    liftNormX = constrain(liftNormX, -100, 100);

    const bool chassisButtonPressed = digitalRead(CHASSIS_SW_PIN) == LOW;
    const bool liftButtonPressed = digitalRead(LIFT_SW_PIN) == LOW;
    const String dir = directionText(rawX, rawY);

    char packet[128];
    snprintf(packet,
             sizeof(packet),
             "JOY,%lu,%s,%d,%d,%d,%d,%d,%d,%d,%d",
             static_cast<unsigned long>(packetSeq++),
             dir.c_str(),
             rawX,
             rawY,
             normX,
             normY,
             chassisButtonPressed ? 1 : 0,
             liftRawX,
             liftNormX,
             liftButtonPressed ? 1 : 0);

    if (SerialBT.connected())
    {
        SerialBT.println(packet);
    }

    Serial.print("[TX] ");
    Serial.println(packet);
}
