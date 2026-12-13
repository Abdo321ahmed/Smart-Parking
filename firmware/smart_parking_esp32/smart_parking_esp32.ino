/***************************************************
 * Smart Parking System - ESP32 firmware
 * RFID access control with server-side verification.
 *
 * Based on "Arduino RFID Parking Access Control" by Emre Güler (MIT License)
 * https://github.com/emregulerr/arduino-rfid-parking-access-control
 *
 * Libraries (Library Manager):
 *   MFRC522, LiquidCrystal_I2C (Frank de Brabander), ESP32Servo, ArduinoJson (v7)
 *
 * Wiring (ESP32 DevKit, 3.3V logic):
 *   RC522  : SDA/SS=5, SCK=18, MOSI=23, MISO=19, RST=27, VCC=3.3V   (NOT 5V)
 *   LCD I2C: SDA=21, SCL=22, VCC=5V (VIN)
 *   Servo  : Signal=13, VCC=5V (VIN)  -> use an external 5V supply if the board resets
 *   HC-SR04: Trig=25, Echo=26 through a voltage divider (e.g. 1k + 2k) because Echo is 5V, VCC=5V
 *   LDR    : 3.3V -- LDR --+-- GPIO34 ; +-- 10k -- GND
 ***************************************************/

#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <SPI.h>
#include <MFRC522.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>

// ---------- CONFIG ----------
const char* WIFI_SSID      = "YOUR_WIFI_NAME";
const char* WIFI_PASSWORD  = "YOUR_WIFI_PASSWORD";
const char* SERVER_URL     = "http://192.168.1.10:3000/api/access/check";  // PC running the backend
const char* DEVICE_API_KEY = "change-me-device-key";                       // same as DEVICE_API_KEY in .env

// ---------- PINS ----------
#define SS_PIN      5
#define RST_PIN     27
#define SERVO_PIN   13
#define TRIG_PIN    25
#define ECHO_PIN    26
#define LDR_PIN     34   // ADC1 pin (ADC2 conflicts with Wi-Fi)

// ---------- TUNING ----------
const int  LDR_THRESHOLD     = 1600;   // ESP32 ADC is 12-bit (0-4095). Original Nano used 400 of 1023. Calibrate!
const int  GATE_CLOSED_ANGLE = 180;
const int  GATE_OPEN_ANGLE   = 90;
const int  VEHICLE_DIST_CM   = 10;     // vehicle detected when closer than this
const unsigned long APPROACH_TIMEOUT_MS = 15000;  // close again if no vehicle arrives
const unsigned long PASS_TIMEOUT_MS     = 20000;  // safety timeout while waiting for vehicle to clear

MFRC522 rfid(SS_PIN, RST_PIN);
LiquidCrystal_I2C lcd(0x27, 16, 2);
Servo barrierServo;

enum AccessResult { ACCESS_ALLOWED, ACCESS_DENIED, ACCESS_ERROR };
bool nightShown = false;
bool idleShown  = false;

// ---------- LCD ----------
void show(const String& l1, const String& l2 = "") {
  lcd.setCursor(0, 0); lcd.print((l1 + "                ").substring(0, 16));
  lcd.setCursor(0, 1); lcd.print((l2 + "                ").substring(0, 16));
}

// ---------- Wi-Fi ----------
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  show("Connecting WiFi", "...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) delay(250);
  idleShown = false;
}

// ---------- ultrasonic ----------
long readDistanceCm() {
  digitalWrite(TRIG_PIN, LOW);  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH); delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  long duration = pulseIn(ECHO_PIN, HIGH, 30000);   // 30 ms timeout
  if (duration == 0) return 200;                    // nothing in range
  long d = duration / 58;
  return d > 200 ? 200 : d;
}

// ---------- server check ----------
AccessResult checkCard(const String& uid, String& name) {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  if (WiFi.status() != WL_CONNECTED) return ACCESS_ERROR;

  HTTPClient http;
  http.setTimeout(4000);
  http.begin(SERVER_URL);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("x-api-key", DEVICE_API_KEY);

  JsonDocument req;
  req["uid"] = uid;
  String body;
  serializeJson(req, body);

  int code = http.POST(body);
  AccessResult result = ACCESS_ERROR;
  if (code == 200) {
    JsonDocument res;
    if (!deserializeJson(res, http.getString())) {
      name = res["name"] | "";
      result = (res["allowed"] | false) ? ACCESS_ALLOWED : ACCESS_DENIED;
    }
  }
  http.end();
  return result;
}

// ---------- gate cycle ----------
void runGateCycle() {
  barrierServo.write(GATE_OPEN_ANGLE);

  // 1) wait for the vehicle to reach the barrier
  unsigned long t = millis();
  bool arrived = false;
  while (millis() - t < APPROACH_TIMEOUT_MS) {
    if (readDistanceCm() <= VEHICLE_DIST_CM) { arrived = true; break; }
    delay(100);
  }

  // 2) wait for the vehicle to clear the barrier
  if (arrived) {
    t = millis();
    while (millis() - t < PASS_TIMEOUT_MS) {
      if (readDistanceCm() > VEHICLE_DIST_CM) break;
      delay(100);
    }
    delay(2000);
  }

  barrierServo.write(GATE_CLOSED_ANGLE);
  show(arrived ? "PASSAGE DONE!" : "GATE CLOSED", arrived ? "" : "No vehicle");
  delay(1500);
}

String uidToHex() {
  String s;
  for (byte i = 0; i < rfid.uid.size; i++) {
    if (rfid.uid.uidByte[i] < 0x10) s += "0";
    s += String(rfid.uid.uidByte[i], HEX);
  }
  s.toUpperCase();
  return s;
}

void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);
  lcd.init();
  lcd.backlight();

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);

  barrierServo.attach(SERVO_PIN);
  barrierServo.write(GATE_CLOSED_ANGLE);

  SPI.begin();
  rfid.PCD_Init();

  connectWiFi();
  Serial.println(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "WiFi failed");
}

void loop() {
  // Night mode: system inactive in the dark (original project behavior)
  if (analogRead(LDR_PIN) < LDR_THRESHOLD) {
    if (!nightShown) { show("SYSTEM CLOSED!", "Night mode"); nightShown = true; idleShown = false; }
    delay(500);
    return;
  }
  nightShown = false;

  if (!idleShown) { show("SCAN YOUR CARD", WiFi.status() == WL_CONNECTED ? "" : "WiFi offline"); idleShown = true; }

  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) { delay(50); return; }

  String uid = uidToHex();
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
  Serial.println("Card: " + uid);

  show("Checking...");
  String name;
  AccessResult r = checkCard(uid, name);

  if (r == ACCESS_ALLOWED) {
    show("WELCOME!", name);
    runGateCycle();
  } else if (r == ACCESS_DENIED) {
    show("UNAUTHORIZED", "CARD!");
    delay(2000);
  } else {
    show("SERVER ERROR", "Try again");
    delay(2000);
  }
  idleShown = false;
}
