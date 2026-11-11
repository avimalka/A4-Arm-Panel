#include <Arduino.h>
#include "USB.h"
#include "USBHID.h"

// Two-position toggles. Common side of every switch is wired to GND.
// Each pin is INPUT_PULLUP, so closed to GND is ON and open is OFF.
static const int kTwoWayPins[8] = {11, 12, 13, 15, 16, 17, 18, 21};

// Three-position toggle. Same wiring: both legs are INPUT_PULLUP, common to GND.
//   A LOW,  B HIGH = LEFT
//   A HIGH, B HIGH = CENTER
//   A HIGH, B LOW  = RIGHT
// GPIO 38 is leg A, GPIO 39 is leg B. Swap the two numbers if Left and Right
// come out backwards on the bench.
static const int kThreeWayA = 38;
static const int kThreeWayB = 39;

// Onboard RGB LED. v1.0 and most N16R8 clones use GPIO 48.
// DevKitC-1 v1.1 uses GPIO 38, which is also the 3-way leg, so that pin is
// lit once and then released. The LED keeps the color.
static const int kLedPinV10 = 48;
static const int kLedPinV11 = 38;

// Resistor-ladder rotaries and the DROP INTVL pot. 12-bit ADC, about 0-3.3 V.
static const int kRotaryPins[4] = {1, 2, 4, 5};
static const int kPotPin = 6;
// How many clicks each ladder has. A ladder of N equal resistors, bottom at
// GND, puts click k near k * 4095 / N. Rot 1 uses that. Rot 2-4 use the
// measured clicks below, which sit on the same spacing.
static const int kRotaryCount[4] = {12, 6, 7, 7};
static const int kRot2Steps[] = {0, 620, 1200, 1900, 2600, 3300};
static const int kRot3Steps[] = {0, 500, 1000, 1600, 2200, 2800, 3500};
static const int kRot4Steps[] = {0, 520, 1070, 1600, 2200, 2800, 3500};
// Larger than the leftover wobble, smaller than half a real click.
static const int kStepHysteresis = 80;

// Yellow LED: GPIO 8 -> 220 ohm -> LED anode, cathode to GND.
// On at this PWM duty, except Rot1 position 12, which turns it off.
// 0 is off, 255 is full brightness.
static const int kYellowLed = 8;
static const int kYellowLedDuty = 12;
static const uint32_t kPrintPeriodMs = 500;

struct SwitchState {
    int twoWay[8];
    int threeA;
    int threeB;
};

static SwitchState lastState;
static bool haveLast = false;
static uint32_t lastPrintMs = 0;
// Last accepted click for each rotary, or -1 until the first reading.
static int heldStep[4] = {-1, -1, -1, -1};

// Windows buttons 1-8 are the toggles. 9 is 3-way left, 10 is 3-way right,
// 43 is 3-way center (off). 11-42 are one held button per rotary click.
static const int kBtnThreeLeft = 8;
static const int kBtnThreeRight = 9;
static const int kBtnThreeCenter = 42;
static const int kBtnRot1 = 10;
static const int kBtnRot2 = 22;
static const int kBtnRot3 = 28;
static const int kBtnRot4 = 35;
// Hold the last pot reading until the raw value moves by more than this.
static const int kAxisDeadband = 10;
// The track is flat at both stops. Axis travel uses only the span that moves.
static const int kPotRawMin = 500;
static const int kPotRawMax = 3600;
static const uint8_t kJoyReportId = 1;

// Generic Desktop / Joystick. Axis X is signed: pot 50% is 0, the middle.
// Then 64 buttons, bit 0 = button 1.
static const uint8_t kReportDescriptor[] = {
    0x05, 0x01, 0x09, 0x04, 0xA1, 0x01, 0x85, kJoyReportId, 0x05, 0x01, 0x09, 0x30, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, 0x05, 0x09, 0x19, 0x01, 0x29, 0x40, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95,
    0x40, 0x81, 0x02, 0xC0};

struct JoyReport {
    int16_t axisX;
    uint8_t buttons[8];
} __attribute__((packed));

class PanelJoystick : public USBHIDDevice {
public:
    PanelJoystick() : hid() {
        static bool added = false;
        if (!added) {
            added = true;
            hid.addDevice(this, sizeof(kReportDescriptor));
        }
    }

    void begin() {
        hid.begin();
    }

    bool ready() {
        return hid.ready();
    }

    bool send(const JoyReport& report) {
        if (!hid.ready()) {
            return false;
        }
        return hid.SendReport(kJoyReportId, &report, sizeof(report), 20);
    }

    uint16_t _onGetDescriptor(uint8_t* dst) override {
        memcpy(dst, kReportDescriptor, sizeof(kReportDescriptor));
        return sizeof(kReportDescriptor);
    }

private:
    USBHID hid;
};

static PanelJoystick panelJoy;

// UART socket is Serial0. With TinyUSB CDC, Serial is the native USB port.
static void emit(const char* text) {
    Serial0.println(text);
    Serial.println(text);
}

static void setupPins() {
    for (int i = 0; i < 8; i++) {
        pinMode(kTwoWayPins[i], INPUT_PULLUP);
    }
    pinMode(kThreeWayA, INPUT_PULLUP);
    pinMode(kThreeWayB, INPUT_PULLUP);

    ledcAttach(kYellowLed, 5000, 8);
}

// Rot1 click 12 is the off position. Every other click uses the set brightness.
static void setYellowLed(int rot1Pos) {
    ledcWrite(kYellowLed, rot1Pos == 12 ? 0 : kYellowLedDuty);
}

// Five reads, keep the middle one, so a single spike cannot jump a click.
static int readMedian(int pin) {
    int sample[5];
    for (int i = 0; i < 5; i++) {
        sample[i] = analogRead(pin);
    }
    for (int i = 1; i < 5; i++) {
        int value = sample[i];
        int j = i;
        while (j > 0 && sample[j - 1] > value) {
            sample[j] = sample[j - 1];
            j--;
        }
        sample[j] = value;
    }
    return sample[2];
}

static int stepCenter(int rotary, int index) {
    if (rotary == 1) {
        return kRot2Steps[index];
    }
    if (rotary == 2) {
        return kRot3Steps[index];
    }
    if (rotary == 3) {
        return kRot4Steps[index];
    }
    return index * 4095 / kRotaryCount[0];
}

static int distanceTo(int raw, int center) {
    return raw > center ? raw - center : center - raw;
}

// Stay on the current click until the reading is clearly closer to another one.
static int latchStep(int rotary, int raw) {
    const int count = kRotaryCount[rotary];
    int nearest = 0;
    int nearestDist = distanceTo(raw, stepCenter(rotary, 0));
    for (int i = 1; i < count; i++) {
        int dist = distanceTo(raw, stepCenter(rotary, i));
        if (dist < nearestDist) {
            nearest = i;
            nearestDist = dist;
        }
    }

    int held = heldStep[rotary];
    if (held < 0 || held >= count) {
        heldStep[rotary] = nearest;
        return nearest;
    }

    int heldDist = distanceTo(raw, stepCenter(rotary, held));
    if (nearest != held && nearestDist + kStepHysteresis < heldDist) {
        heldStep[rotary] = nearest;
    }
    return heldStep[rotary];
}

// 0 at the low end of the moving span, 4095 at the high end.
static int potInWindow(int raw) {
    if (raw < kPotRawMin) {
        raw = kPotRawMin;
    }
    if (raw > kPotRawMax) {
        raw = kPotRawMax;
    }
    return (raw - kPotRawMin) * 4095 / (kPotRawMax - kPotRawMin);
}

static int potPercent(int raw) {
    return potInWindow(raw) * 100 / 4095;
}

static SwitchState readSwitches() {
    SwitchState state;
    for (int i = 0; i < 8; i++) {
        state.twoWay[i] = digitalRead(kTwoWayPins[i]);
    }
    state.threeA = digitalRead(kThreeWayA);
    state.threeB = digitalRead(kThreeWayB);
    return state;
}

static bool sameState(const SwitchState& a, const SwitchState& b) {
    for (int i = 0; i < 8; i++) {
        if (a.twoWay[i] != b.twoWay[i]) {
            return false;
        }
    }
    return a.threeA == b.threeA && a.threeB == b.threeB;
}

static const char* threeWayPosition(int legA, int legB) {
    if (legA == LOW && legB == HIGH) {
        return "LEFT";
    }
    if (legA == HIGH && legB == HIGH) {
        return "CENTER";
    }
    if (legA == HIGH && legB == LOW) {
        return "RIGHT";
    }
    return "BOTH";
}

// Closed to GND is ON.
static bool isOn(int level) {
    return level == LOW;
}

static const char* onOff(int level) {
    return isOn(level) ? "ON" : "OFF";
}

// Accept a toggle reading only after it has sat still for 20 ms.
static SwitchState debouncedSwitches() {
    static SwitchState stable;
    static SwitchState lastRaw;
    static uint32_t changedAt = 0;
    static bool have = false;

    SwitchState raw = readSwitches();
    uint32_t now = millis();
    if (!have) {
        stable = raw;
        lastRaw = raw;
        changedAt = now;
        have = true;
        return stable;
    }
    if (!sameState(raw, lastRaw)) {
        lastRaw = raw;
        changedAt = now;
    } else if (now - changedAt >= 20) {
        stable = raw;
    }
    return stable;
}

static int stablePot(int raw) {
    static int held = -1;
    if (held < 0 || distanceTo(raw, held) > kAxisDeadband) {
        held = raw;
    }
    return held;
}

struct PanelInput {
    SwitchState sw;
    int rotRaw[4];
    int rotPos[4];
    int potRaw;
};

static PanelInput readPanel() {
    PanelInput in;
    in.sw = debouncedSwitches();
    for (int i = 0; i < 4; i++) {
        in.rotRaw[i] = readMedian(kRotaryPins[i]);
        in.rotPos[i] = latchStep(i, in.rotRaw[i]) + 1;
    }
    in.potRaw = stablePot(readMedian(kPotPin));
    return in;
}

static void setButton(JoyReport& report, int index) {
    report.buttons[index >> 3] |= (uint8_t)(1u << (index & 7));
}

static void fillReport(const PanelInput& in, JoyReport& report) {
    memset(&report, 0, sizeof(report));
    for (int i = 0; i < 8; i++) {
        if (isOn(in.sw.twoWay[i])) {
            setButton(report, i);
        }
    }
    // Both legs closed is a fault, so none of the three buttons is pressed.
    if (in.sw.threeA == LOW && in.sw.threeB == HIGH) {
        setButton(report, kBtnThreeLeft);
    } else if (in.sw.threeA == HIGH && in.sw.threeB == LOW) {
        setButton(report, kBtnThreeRight);
    } else if (in.sw.threeA == HIGH && in.sw.threeB == HIGH) {
        setButton(report, kBtnThreeCenter);
    }
    setButton(report, kBtnRot1 + in.rotPos[0] - 1);
    setButton(report, kBtnRot2 + in.rotPos[1] - 1);
    setButton(report, kBtnRot3 + in.rotPos[2] - 1);
    setButton(report, kBtnRot4 + in.rotPos[3] - 1);

    // Midpoint of the moving span is axis center. The ends of that span are the stops.
    int shaped = potInWindow(in.potRaw);
    int32_t target = ((int32_t)shaped * 2 - 4095) * 32767 / 4095;
    if (target > 32767) {
        target = 32767;
    }
    if (target < -32767) {
        target = -32767;
    }
    report.axisX = (int16_t)target;
}

static bool sameReport(const JoyReport& a, const JoyReport& b) {
    return memcmp(&a, &b, sizeof(JoyReport)) == 0;
}

// Toggles: 11=ON 12=OFF ... 38=OFF 39=OFF CENTER | Rot1=2450 (pos3) ... | Pot=3100 (76%)
static void printState(const PanelInput& in) {
    char line[240];
    int used = snprintf(line, sizeof(line), "Toggles:");
    for (int i = 0; i < 8 && used > 0 && used < static_cast<int>(sizeof(line)); i++) {
        used += snprintf(line + used, sizeof(line) - used, " %d=%s",
                         kTwoWayPins[i], onOff(in.sw.twoWay[i]));
    }
    if (used > 0 && used < static_cast<int>(sizeof(line))) {
        used += snprintf(line + used, sizeof(line) - used, " %d=%s %d=%s %s |",
                         kThreeWayA, onOff(in.sw.threeA), kThreeWayB, onOff(in.sw.threeB),
                         threeWayPosition(in.sw.threeA, in.sw.threeB));
    }
    for (int i = 0; i < 4 && used > 0 && used < static_cast<int>(sizeof(line)); i++) {
        used += snprintf(line + used, sizeof(line) - used, " Rot%d=%d (pos%d)",
                         i + 1, in.rotRaw[i], in.rotPos[i]);
    }
    if (used > 0 && used < static_cast<int>(sizeof(line))) {
        snprintf(line + used, sizeof(line) - used, " | Pot=%d (%d%%)", in.potRaw, potPercent(in.potRaw));
    }
    emit(line);
}

static void sendJoystick(const PanelInput& in) {
    static JoyReport lastSent;
    static bool haveSent = false;
    static uint32_t lastSentMs = 0;

    JoyReport report;
    fillReport(in, report);
    uint32_t now = millis();
    bool due = !haveSent || !sameReport(report, lastSent) || now - lastSentMs >= 50;
    if (!due || !panelJoy.ready()) {
        return;
    }
    if (panelJoy.send(report)) {
        lastSent = report;
        haveSent = true;
        lastSentMs = now;
    }
}

static void turnLedOn() {
    // Brightness is 0-255 per channel. White, bright enough to see.
    rgbLedWrite(kLedPinV10, 80, 80, 80);
    rgbLedWrite(kLedPinV11, 80, 80, 80);
    rmtDeinit(kLedPinV11);
}

void setup() {
    // The joystick object registers its HID report from its constructor, before
    // the core starts USB. begin() only arms report sending.
    panelJoy.begin();
    Serial.begin(115200);
    Serial.setTxTimeoutMs(10);
    Serial0.begin(115200);

    analogReadResolution(12);

    turnLedOn();
    setupPins();

    emit("A4 Arm Panel joystick. Native USB, 115200.");
    emit("Btn 1-8 toggles, 9 left, 10 right, 11-22 Rot1, 23-28 Rot2, 29-35 Rot3, 36-42 Rot4. Axis X = pot.");

    uint32_t start = millis();
    while (!Serial && millis() - start < 2000) {
        delay(50);
    }

    PanelInput in = readPanel();
    setYellowLed(in.rotPos[0]);
    sendJoystick(in);
    printState(in);
    lastState = in.sw;
    haveLast = true;
    lastPrintMs = millis();
}

void loop() {
    PanelInput in = readPanel();
    setYellowLed(in.rotPos[0]);
    sendJoystick(in);

    bool changed = !haveLast || !sameState(in.sw, lastState);
    uint32_t nowMs = millis();
    if (changed || nowMs - lastPrintMs >= kPrintPeriodMs) {
        printState(in);
        lastState = in.sw;
        haveLast = true;
        lastPrintMs = nowMs;
    } else {
        delay(5);
    }
}
