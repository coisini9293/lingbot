#include <Arduino.h>
#include "BluetoothSerial.h"

BluetoothSerial SerialBT;
HardwareSerial stm32Serial(2);

static constexpr const char *SENDER_BT_MAC = "90:38:0C:A2:61:DE";
static constexpr const char *RECEIVER_LOCAL_MAC = "A0:A3:B3:2E:8B:C2";
static constexpr const char *BT_DEVICE_NAME = "ESP32_CHASSIS_LIFT_RX";
static constexpr const char *BT_PIN = "1234";

// ESP32 UART2 -> STM32 UART7:
//   ESP32 GPIO17 TX -> STM32 PE7 RX
//   ESP32 GND       -> STM32 GND
static constexpr int STM32_TX_PIN = 17;
static constexpr int STM32_RX_PIN = 16;
static constexpr uint32_t STM32_BAUD = 115200;

String lineBuffer;
bool lastClientConnected = false;

int clampNorm(int value)
{
    if (value > 100)
    {
        return 100;
    }
    if (value < -100)
    {
        return -100;
    }
    return value;
}

void sendControlToStm32(int normX, int normY, int liftNormX)
{
    char packet[16];
    int packedX;
    int packedY;
    int packedLiftX;

    normX = clampNorm(normX);
    normY = clampNorm(normY);
    liftNormX = clampNorm(liftNormX);

    packedX = normX + 100;
    packedY = normY + 100;
    packedLiftX = liftNormX + 100;

    snprintf(packet, sizeof(packet), "%03d%03d%03d\n", packedX, packedY, packedLiftX);

    stm32Serial.write(reinterpret_cast<const uint8_t *>(packet), strlen(packet));
    stm32Serial.flush();

    Serial.print("[STM32-TX] ");
    Serial.print(packet);
}

void printConnectionState()
{
    const bool connected = SerialBT.hasClient();
    if (connected != lastClientConnected)
    {
        Serial.println(connected ? "[BT] Sender connected." : "[BT] Sender disconnected.");
        if (!connected)
        {
            sendControlToStm32(0, 0, 0);
        }
        lastClientConnected = connected;
    }
}

void handleLine(String line)
{
    char header[8] = {0};
    char dir[20] = {0};
    unsigned long seq = 0;
    int rawX = 0;
    int rawY = 0;
    int normX = 0;
    int normY = 0;
    int sw = 0;
    int liftRawX = 2048;
    int liftNormX = 0;
    int liftSw = 0;

    const int matched = sscanf(line.c_str(),
                               "%7[^,],%lu,%19[^,],%d,%d,%d,%d,%d,%d,%d,%d",
                               header,
                               &seq,
                               dir,
                               &rawX,
                               &rawY,
                               &normX,
                               &normY,
                               &sw,
                               &liftRawX,
                               &liftNormX,
                               &liftSw);

    if (matched >= 8 && strcmp(header, "JOY") == 0)
    {
        Serial.printf("[RX] seq=%lu dir=%s rawX=%d rawY=%d normX=%d normY=%d SW=%s liftRawX=%d liftNormX=%d liftSW=%s\n",
                      seq,
                      dir,
                      rawX,
                      rawY,
                      normX,
                      normY,
                      sw ? "PRESSED" : "RELEASED",
                      liftRawX,
                      liftNormX,
                      liftSw ? "PRESSED" : "RELEASED");

        if (sw)
        {
            normX = 0;
            normY = 0;
        }
        if (matched < 10 || liftSw)
        {
            liftNormX = 0;
        }

        sendControlToStm32(normX, normY, liftNormX);
        return;
    }

    Serial.print("[BT] Ignored: ");
    Serial.println(line);
}

void setup()
{
    Serial.begin(115200);
    delay(1000);

    Serial.println();
    Serial.println("=== ESP32 Chassis/Lift Receiver ===");
    Serial.println("BT packet: JOY,seq,dir,rawX,rawY,normX,normY,SW,liftRawX,liftNormX,liftSW");
    Serial.println("STM32 packet: XXXYYYZZZ, chassis XXXYYY is the old chassis packet, ZZZ=liftX+100");
    Serial.println("STM32 UART: GPIO17 TX -> UART7 RX PE7, 115200 8N1");

    stm32Serial.begin(STM32_BAUD, SERIAL_8N1, STM32_RX_PIN, STM32_TX_PIN);

    if (!SerialBT.begin(BT_DEVICE_NAME))
    {
        Serial.println("[BT] Bluetooth start failed.");
        while (true)
        {
            delay(1000);
        }
    }
    SerialBT.setPin(BT_PIN, strlen(BT_PIN));

    Serial.println("[BT] Waiting for sender.");
    sendControlToStm32(0, 0, 0);
}

void loop()
{
    printConnectionState();

    while (SerialBT.available())
    {
        const char c = static_cast<char>(SerialBT.read());
        if (c == '\n')
        {
            lineBuffer.trim();
            handleLine(lineBuffer);
            lineBuffer = "";
        }
        else if (c != '\r')
        {
            lineBuffer += c;
            if (lineBuffer.length() > 160)
            {
                lineBuffer = "";
                Serial.println("[BT] Line buffer cleared.");
            }
        }
    }

    delay(5);
}
