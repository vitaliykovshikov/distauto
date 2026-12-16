// ==========================================
// УКРКРАФТ | Версія: v1.5, старт-стоп із декрементом, оновлення через Wi-Fi (тест клапана, полярність реле в NVS; Bluetooth вимкнено за замовчуванням)
// Автоматика ректифікації: ESP32 + DS18B20 + Реле (НВ клапан) + OLED + OTA (Bluetooth опційно: DISTAUTO_ENABLE_BT 1)
// Wi-Fi: мережа "Kolona" (пароль: 12345678) -> http://192.168.4.1
// Bluetooth (лише якщо DISTAUTO_ENABLE_BT=1): "ESP32_Kolona"
// ==========================================

// Set to 0 for a USB-flashed diagnostic build without the ElegantOTA library.
#ifndef DISTAUTO_ENABLE_OTA
#define DISTAUTO_ENABLE_OTA 1
#endif

// Bluetooth Classic додає ~700 КБ flash і десятки КБ RAM. За замовчуванням вимкнено.
#ifndef DISTAUTO_ENABLE_BT
#define DISTAUTO_ENABLE_BT 0
#endif

#include <WiFi.h>
#include <WebServer.h>
#if DISTAUTO_ENABLE_OTA
#include <ElegantOTA.h>
#endif
#include <Preferences.h>
#include "OneWire.h"
#include "DallasTemperature.h"
#include <esp_task_wdt.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#if DISTAUTO_ENABLE_BT
#include "BluetoothSerial.h"
#endif
#include <stdlib.h>
#include <ctype.h>
#ifndef DISTAUTO_SIMULATOR
#include <esp_system.h>
#endif

#if DISTAUTO_ENABLE_BT
#if !defined(CONFIG_BT_ENABLED) || !defined(CONFIG_BLUEDROID_ENABLED)
#error Bluetooth is not enabled! Please run `make menuconfig` to enable it
#endif
BluetoothSerial SerialBT;
#endif

// ---------- Wi-Fi ----------
const char* AP_SSID = "Kolona";
const char* AP_PASS = "12345678";

// ---------- Піни ----------
const int PIN_RELAY   = 23;
const int PIN_ONEWIRE = 4;
const int PIN_SDA     = 21;
const int PIN_SCL     = 22;
const uint8_t OLED_ADDR = 0x3C;

const unsigned long SENSOR_FAIL_MS = 5000;

// Декремент не знижує швидкість більше ніж до цієї частки початкової.
const float MIN_RATE_FACTOR = 0.4f;

// ---------- Типи ----------
enum Mode { M_IDLE, M_CALIB, M_STARTSTOP, M_TEST };

// ---------- Налаштування ----------
float tAlarm = 82.0;
float flowMlS = 5.0;

// ---------- Стан ----------
OneWire oneWire(PIN_ONEWIRE);
DallasTemperature sensors(&oneWire);
WebServer server(80);
Preferences prefs;
Adafruit_SSD1306 display(128, 64, &Wire, -1);

bool oledOk = false;
float temperature = NAN;
unsigned long lastGoodRead = 0, lastRequest = 0, cycleStart = 0;
bool conversionPending = false;

Mode mode = M_IDLE;
bool coolingBlock = false;
bool manualStop = false;
bool valveIsOpen = false;
unsigned long openedAt = 0;

float baseRate = 0, rateFactor = 1.0;
unsigned long pulsePeriod = 10000, pulseOpen = 0;
bool idleValveClosed = false;

String statusText = "ГОТОВО";
const char* statusShort = "IDLE";
char infoText[140] = "";
char oledInfo[24] = "";

void beginRun();
void endRun(const char* result);
void accountRun(float ml);

// ---------- Керування реле (НВ клапан) ----------
// Рівень на піні реле, коли напруга на клапан ПОДАЄТЬСЯ (НВ клапан ЗАКРИТИЙ).
// Типовий модуль реле Active-LOW: LOW -> реле увімкнене -> 220 В -> клапан закритий;
//                                 HIGH -> реле вимкнене -> 0 В -> клапан відкритий.
// Рівень можна змінити без перепрошивки: вебінтерфейс -> «Тест клапана» (зберігається в NVS).
#ifndef VALVE_CLOSED_LEVEL
#define VALVE_CLOSED_LEVEL LOW
#endif
int valveClosedLevel = VALVE_CLOSED_LEVEL;
int relayPinLevel = -1;
bool testVoltageOn = false;
int valveOpenLevel() { return valveClosedLevel == HIGH ? LOW : HIGH; }
void setRelay(int level) { relayPinLevel = level; digitalWrite(PIN_RELAY, level); }
void valveOpen() {
  if (!valveIsOpen) { valveIsOpen = true; openedAt = millis(); }
  setRelay(valveOpenLevel());
}
void valveClose() {
  if (valveIsOpen) {
    accountRun((millis() - openedAt) / 1000.0f * flowMlS);
    valveIsOpen = false;
  }
  setRelay(valveClosedLevel);
}

void setStatus(const String& ua, const char* en) { statusText = ua; statusShort = en; }
void bootLog(const char* message) { Serial.printf("[BOOT] %s\n",message);Serial.flush(); }
const char* b(bool v) { return v ? "true" : "false"; }

void applyTiming() {
  float rate = baseRate * rateFactor;
  if(!isfinite(rate)||rate<=0||!isfinite(flowMlS)||flowMlS<=0){pulsePeriod=10000;pulseOpen=0;return;}
  float duty = (rate / 3600.0f) / flowMlS;
  unsigned long per = 10000UL;
  unsigned long op = (unsigned long)lroundf(per * duty);
  if (op < 200UL) {
    float p2 = 200.0f / duty;
    per = (unsigned long)ceilf(p2);
    op = 200UL;
  }
  pulsePeriod = per;
  pulseOpen = op;
}

void endToIdle(const char* reason) {
  valveClose();
  endRun(reason);
  idleValveClosed = true;
  mode = M_IDLE;
  manualStop = false;
  coolingBlock = false;
  setStatus("ГОТОВО: очікування", "IDLE");
  infoText[0] = 0;
  oledInfo[0] = 0;
}

void runPulse(unsigned long period, unsigned long open) {
  unsigned long now = millis();
  unsigned long ph = now - cycleStart;
  if (ph >= period) { cycleStart = now; ph = 0; }
  if (ph < open) valveOpen(); else valveClose();
}

void updateDisplay() {
  static unsigned long last = 0;
  if (!oledOk || millis() - last < 500) return;
  last = millis();
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(0, 0);
  if (isnan(temperature)) display.print("--.--");
  else display.printf("%.2f", temperature);
  display.print(" C");

  display.setTextSize(1);
  display.setCursor(0, 20);
  display.print(statusShort);
  display.setCursor(0, 32);
  display.print(oledInfo);
  display.setCursor(0, 44);
  display.print("Valve: ");
  display.print(valveIsOpen ? "OPEN" : "CLOSED");
  display.setCursor(0, 56);
  display.print("UKRKRAFT 1.5 ST-STOP");
  display.display();
}

#include "RunFeatures.h"

#include "WebPage.h"

float argF(const char* n) {
  String s = server.arg(n);
  s.replace(',', '.');
  const char* start = s.c_str();
  char* end;
  float value = strtof(start, &end);
  if (end == start) return NAN;
  while (*end && isspace((unsigned char)*end)) end++;
  return (*end || !isfinite(value)) ? NAN : value;
}

void handleRoot() { server.send_P(200, "text/html; charset=utf-8", PAGE); }

void handleStatus() {
  char buf[1000];
  char tbuf[16];
  if (isnan(temperature)) strcpy(tbuf, "null"); else snprintf(tbuf, sizeof(tbuf), "%.2f", temperature);
  const char* modeS = mode == M_TEST ? "TEST" : mode == M_STARTSTOP ? "STARTSTOP" : mode == M_IDLE ? "IDLE" : "CALIB";
  snprintf(buf, sizeof(buf),
    R"JSON({"temp":%s,"status":"%s","info":"%s","mode":"%s","valve":%s,"manualStop":%s,"tAlarm":%.1f,"flow":%.4f,"rate":%.2f,"factor":%.4f,"relayPin":%d,"voltageLevel":%d,"voltageOn":%s})JSON",
    tbuf, statusText.c_str(), infoText, modeS, b(valveIsOpen), b(manualStop), tAlarm, flowMlS,
    currentRate(), rateFactor, relayPinLevel, valveClosedLevel, b(relayPinLevel == valveClosedLevel));
  server.send(200, "application/json; charset=utf-8", buf);
}

void handleStop() {
  if (mode != M_STARTSTOP) { server.send(409, "text/plain; charset=utf-8", "Відбір не запущено"); return; }
  manualStop = server.arg("on") == "1";
  if (manualStop) valveClose();
  server.send(200, "text/plain", "OK");
}

void handleSet() {
  if (mode != M_IDLE) { server.send(400, "text/plain; charset=utf-8", "Недоступно під час відбору"); return; }
  float ta = argF("talarm"), flow = argF("flow");
  if (!isfinite(ta) || ta <= startStop.close || ta > 125 || !isfinite(flow) || flow <= 0 || flow > 1000) {
    server.send(400, "text/plain; charset=utf-8", "Аварійна температура має бути вище температури закриття (до 125 °C), витрата клапана — 0..1000 мл/с"); return;
  }
  valveClose();
  tAlarm = ta;
  flowMlS = flow;
  prefs.putFloat("tAlarm", tAlarm);
  prefs.putFloat("flow", flowMlS);
  server.send(200, "text/plain; charset=utf-8", "Збережено");
}

void handleCalibTest() {
  if (mode != M_IDLE) { server.send(409, "text/plain", "IDLE only"); return; }
  float requested=argF("sec");
  if(!isfinite(requested)||requested<1||requested>60||floorf(requested)!=requested){server.send(400,"text/plain","Use 1..60 seconds");return;}
  int sec=(int)requested;
  mode = M_CALIB;
  valveOpen();
  delay(sec * 1000UL);
  valveClose();
  mode = M_IDLE;
  idleValveClosed = true;
  server.send(200, "text/plain", "Тест завершено! Виміряйте об'єм у циліндрі.");
}

void handleCalibSave() {
  if (mode != M_IDLE) { server.send(409, "text/plain", "IDLE only"); return; }
  float sec = argF("sec");
  float ml = argF("ml");
  if (isfinite(sec) && isfinite(ml) && sec > 0 && ml > 0 && ml / sec <= 1000) {
    valveClose();
    flowMlS = ml / sec;
    prefs.putFloat("flow", flowMlS);
    server.send(200, "text/plain", String("Збережено! Нова швидкість: ") + flowMlS + " мл/с");
  } else {
    server.send(400, "text/plain", "Невірні дані");
  }
}

// ---------- Тест клапана ----------
// /relay/test?state=off — зняти напругу з клапана; state=on — подати; state=end — завершити тест.
// Під час тесту автоматика реле не перемикає; датчик і аварійна температура не потрібні.
void handleRelayTest() {
  String st = server.arg("state");
  if (st == "end") {
    if (mode == M_TEST) { mode = M_IDLE; if (idleValveClosed) valveClose(); else valveOpen(); oledInfo[0] = 0; infoText[0] = 0; }
    server.send(200, "text/plain; charset=utf-8", "Тест завершено: реле повернуто у стан очікування"); return;
  }
  if (st != "off" && st != "on") { server.send(400, "text/plain", "state: off|on|end"); return; }
  if (mode != M_IDLE && mode != M_TEST) { server.send(409, "text/plain; charset=utf-8", "Спочатку зупиніть поточний процес"); return; }
  mode = M_TEST;
  testVoltageOn = st == "on";
  if (testVoltageOn) valveClose(); else valveOpen();
  server.send(200, "text/plain; charset=utf-8", testVoltageOn ? "ТЕСТ: напругу подано" : "ТЕСТ: напругу знято");
}
// /relay/polarity?level=LOW|HIGH — рівень піна, при якому на клапан подається напруга.
void handleRelayPolarity() {
  String lv = server.arg("level");
  if (lv != "LOW" && lv != "HIGH") { server.send(400, "text/plain", "level: LOW|HIGH"); return; }
  if (mode != M_IDLE && mode != M_TEST) { server.send(409, "text/plain; charset=utf-8", "Спочатку зупиніть поточний процес"); return; }
  valveClosedLevel = lv == "HIGH" ? HIGH : LOW;
  prefs.putULong("relayOn", (unsigned long)valveClosedLevel);
  if (mode == M_TEST) { if (testVoltageOn) valveClose(); else valveOpen(); }
  else { if (idleValveClosed) valveClose(); else valveOpen(); }
  server.send(200, "text/plain; charset=utf-8", "Збережено");
}

void readTemperature() {
  unsigned long now = millis();
  if (!conversionPending && now - lastRequest >= 1000) {
    sensors.requestTemperatures();
    lastRequest = now;
    conversionPending = true;
  } else if (conversionPending && now - lastRequest >= 800) {   
    float t = sensors.getTempCByIndex(0);
    conversionPending = false;
    if (t != DEVICE_DISCONNECTED_C && t > -50 && t < 125) {
      temperature = t;
      lastGoodRead = now;
    }
  }
}

void setup() {
  Serial.begin(115200);
  bootLog("UKRKRAFT v1.5 start-stop starting");
  Serial.printf("[BOOT] ElegantOTA: %s\n",DISTAUTO_ENABLE_OTA?"enabled":"DISABLED (diagnostic build)");
#ifndef DISTAUTO_SIMULATOR
  Serial.printf("[BOOT] reset=%d, flash=%lu bytes, heap=%lu bytes\n",(int)esp_reset_reason(),(unsigned long)ESP.getFlashChipSize(),(unsigned long)ESP.getFreeHeap());
#endif
#if DISTAUTO_ENABLE_BT
  bootLog("Bluetooth init: ESP32_Kolona");
  bootLog(static_cast<bool>(SerialBT.begin("ESP32_Kolona"))?"Bluetooth OK":"Bluetooth FAILED (continuing)");
#else
  bootLog("Bluetooth disabled (DISTAUTO_ENABLE_BT=0)");
#endif

  bootLog("Preferences init");
  bootLog(prefs.begin("col", false)?"Preferences OK":"Preferences FAILED (using defaults)");
  valveClosedLevel = prefs.getULong("relayOn", (unsigned long)valveClosedLevel) == HIGH ? HIGH : LOW;
  pinMode(PIN_RELAY, OUTPUT);
  setRelay(valveOpenLevel()); // Старт в режимі очікування: напруги немає, клапан відкритий
  valveIsOpen = true;
  Serial.printf("[BOOT] relay: voltage ON at pin %s\n", valveClosedLevel == HIGH ? "HIGH" : "LOW");
  tAlarm   = prefs.getFloat("tAlarm", tAlarm);
  flowMlS  = prefs.getFloat("flow", flowMlS);
  initRunFeatures();

  bootLog("I2C init");
  bootLog(Wire.begin(PIN_SDA, PIN_SCL)?"I2C OK":"I2C FAILED");
  Wire.setClock(400000);
  bootLog("OLED init");
  oledOk = display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  bootLog(oledOk?"OLED init returned OK":"OLED allocation/init FAILED (continuing)");

  bootLog("DS18B20 init");
  sensors.begin();
  sensors.setWaitForConversion(false);
  sensors.setResolution(12);
  bootLog("DS18B20 init returned");

  bootLog("WiFi AP init: Kolona");
  bootLog(WiFi.mode(WIFI_AP)?"WiFi AP mode OK":"WiFi AP mode FAILED");
  bootLog(WiFi.softAP(AP_SSID, AP_PASS)?"WiFi softAP OK":"WiFi softAP FAILED");
#ifndef DISTAUTO_SIMULATOR
  Serial.printf("[BOOT] AP IP: %s; heap=%lu bytes\n",WiFi.softAPIP().toString().c_str(),(unsigned long)ESP.getFreeHeap());
#endif

  server.on("/", handleRoot);
  server.on("/status", handleStatus);
  server.on("/stop", handleStop);
  server.on("/set", HTTP_POST, handleSet);
  server.on("/calib/test", handleCalibTest);
  server.on("/calib/save", handleCalibSave);
  server.on("/relay/test", HTTP_POST, handleRelayTest);
  server.on("/relay/polarity", HTTP_POST, handleRelayPolarity);

#if DISTAUTO_ENABLE_OTA
  bootLog("ElegantOTA init");
  ElegantOTA.begin(&server);
  // Запис flash зупиняє loop(), тому погін завершується, а клапан закривається ще до нього.
  ElegantOTA.onStart([]() { endToIdle("оновлення прошивки"); });
  bootLog("ElegantOTA init returned");
#endif
  bootLog("HTTP server init");
  server.begin();
  bootLog("HTTP begin returned; setup complete");

  lastGoodRead = millis();
  cycleStart = millis();
}

void loop() {
  server.handleClient();
#if DISTAUTO_ENABLE_OTA
  ElegantOTA.loop();
#endif

  readTemperature();
  unsigned long now = millis();
  recordRunSample(now);
  updateDisplay();

#if DISTAUTO_ENABLE_BT
  static unsigned long lastBt = 0;
  if (SerialBT.hasClient() && now - lastBt > 2000) {
    lastBt = now;
    SerialBT.printf("Temp: %.2f C | Status: %s | Valve: %s\n", temperature, statusShort, valveIsOpen ? "OPEN" : "CLOSED");
  }
#endif
#ifndef DISTAUTO_SIMULATOR
  static unsigned long lastHeapLog = 0;
  if (now - lastHeapLog > 30000UL) {
    lastHeapLog = now;
    Serial.printf("[HEAP] free=%lu min=%lu maxBlock=%lu\n",(unsigned long)ESP.getFreeHeap(),(unsigned long)ESP.getMinFreeHeap(),(unsigned long)ESP.getMaxAllocHeap());
  }
#endif

  if (mode == M_TEST) {
    if (testVoltageOn) valveClose(); else valveOpen();
    setStatus(testVoltageOn ? "ТЕСТ: напругу на клапан подано" : "ТЕСТ: напругу з клапана знято", "TEST");
    snprintf(infoText, sizeof(infoText), "Пін GPIO%d = %s", PIN_RELAY, relayPinLevel == HIGH ? "HIGH" : "LOW");
    strcpy(oledInfo, testVoltageOn ? "test: 220V ON" : "test: 220V OFF");
    return;
  }
  if (mode == M_IDLE || mode == M_CALIB) {
    if (mode == M_IDLE) { if (idleValveClosed) valveClose(); else valveOpen(); }
    setStatus("ГОТОВО: очікування", "IDLE");
    return;
  }

  if (!isfinite(temperature) || now - lastGoodRead >= SENSOR_FAIL_MS) {
    endToIdle("помилка датчика");
    setStatus("ПОМИЛКА ДАТЧИКА", "SENSOR ERROR");
    return;
  }
  if (temperature >= tAlarm) { endToIdle("перегрів"); return; }
  startStopLoop(now);
}
