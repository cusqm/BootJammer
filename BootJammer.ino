#include <Wire.h>
#include <SPI.h>
#include <math.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <U8g2_for_Adafruit_GFX.h>
#include <RF24.h>
#include "esp_bt.h"
#include "esp_wifi.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "driver/gpio.h"

#define NRF_SCK   4
#define NRF_MISO  5
#define NRF_MOSI  6
#define NRF_CE    20
#define NRF_CSN   21

#define SDA_PIN   0
#define SCL_PIN   1

#define LED_PIN 8

#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_RESET    -1
#define OLED_ADDR     0x3C

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
U8G2_FOR_ADAFRUIT_GFX u8g2_for_adafruit_gfx;

SPIClass spiBus(FSPI);
RF24 radio(NRF_CE, NRF_CSN, 10000000);

const uint8_t pipeAddr[3] = { 0xAA, 0xBB, 0xCC };
uint8_t payload[32];

enum MenuItem { BT_BRUTE, WIFI_BRUTE, DRONE_BRUTE, SPLATTER, TEST_RADIOS, NUM_MENU_ITEMS };
MenuItem selectedMenuItem = BT_BRUTE;

const char *menuLabels[NUM_MENU_ITEMS] = {
  "BT Brute", "Wifi Brute", "Drone Brute", "Splatter", "Test Radio"
};

float menuScroll = 0.0f;

#define HOP_TABLE_MAX 256
uint8_t  hopTable[HOP_TABLE_MAX];
uint16_t hopTableLen = 0;

const uint8_t bleAdv[]      = { 2, 26, 42 };
const uint8_t wifiCenters[] = { 12, 37, 62 };

uint32_t rngState = 0x1234567u;

#define DEBOUNCE_MS 35

enum BtnId { B_UP, B_DOWN, B_SELECT, B_BACK, B_COUNT };

struct AnalogBtn {
  uint8_t pin;
  uint16_t threshold;
  bool invert;
  bool active;
  uint32_t tLast;
};

AnalogBtn btns[B_COUNT] = {
  { 2,  2457, false, false, 0 },
  { 3,  2457, false, false, 0 },
  { 7,  0,    false, false, 0 },
  { 10, 0,    false, false, 0 }
};

uint32_t fastRand() {
  rngState ^= rngState << 13;
  rngState ^= rngState >> 17;
  rngState ^= rngState << 5;
  return rngState;
}

bool isAdcPin(uint8_t p) { return p <= 4; }

uint16_t analogReadPU(uint8_t pin) {
  uint16_t v = analogRead(pin);
  gpio_pullup_en((gpio_num_t)pin);
  gpio_pulldown_dis((gpio_num_t)pin);
  return v;
}

uint16_t readAvgPU(uint8_t pin) {
  uint32_t sum = 0;
  for (int i = 0; i < 32; i++) {
    sum += analogReadPU(pin);
    delayMicroseconds(150);
  }
  return (uint16_t)(sum / 32);
}

void calibrateBtn(AnalogBtn &b) {
  pinMode(b.pin, INPUT_PULLUP);
  if (!isAdcPin(b.pin)) {
    b.invert = false;
    b.threshold = 0;
    b.active = false;
    b.tLast = millis();
    return;
  }
  gpio_pullup_en((gpio_num_t)b.pin);
  delay(40);
  uint16_t base = readAvgPU(b.pin);

  if (base > 2000) {
    b.invert = false;
    b.threshold = (uint16_t)(base * 0.6);
  } else if (base < 500) {
    b.invert = true;
    b.threshold = 2500;
  } else {
    b.invert = false;
    b.threshold = (uint16_t)(base * 0.6);
  }
  b.active = false;
  b.tLast = millis();
}

void calibrateAllButtons() {
  for (int i = 0; i < B_COUNT; i++) calibrateBtn(btns[i]);
}

bool btnDown(AnalogBtn &b) {
  if (!isAdcPin(b.pin)) {
    bool high = (digitalRead(b.pin) == HIGH);
    return b.invert ? high : !high;
  }
  uint16_t raw = analogReadPU(b.pin);
  return b.invert ? (raw > b.threshold) : (raw < b.threshold);
}

bool pressedEdge(AnalogBtn &b) {
  bool now = btnDown(b);
  if (now != b.active && (millis() - b.tLast) > DEBOUNCE_MS) {
    b.tLast = millis();
    b.active = now;
    if (now) return true;
  }
  return false;
}

void waitReleaseBtn(AnalogBtn &b) {
  uint32_t start = millis();
  while (btnDown(b) && millis() - start < 1500) yield();
  b.active = false;
  b.tLast = millis();
}

bool upPressed()     { return pressedEdge(btns[B_UP]); }
bool downPressed()   { return pressedEdge(btns[B_DOWN]); }
bool selectPressed() { return pressedEdge(btns[B_SELECT]); }
bool backPressed()   { return pressedEdge(btns[B_BACK]); }

void drawSignalIcon(int16_t x, int16_t y, bool inverted) {
  for (int i = 0; i < 4; i++) {
    int16_t h = 2 + i * 2;
    if (inverted) display.fillRect(x + i * 3, y + 7 - h, 2, h, SSD1306_BLACK);
    else          display.fillRect(x + i * 3, y + 7 - h, 2, h, SSD1306_WHITE);
  }
}

void initDisplay() {
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    for (;;) yield();
  }
  display.clearDisplay();
  display.display();
}

void drawHeader(const String &title) {
  display.fillRect(0, 0, SCREEN_WIDTH, 14, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_BLACK);
  display.setCursor(5, 3);
  display.print(title);
  drawSignalIcon(SCREEN_WIDTH - 18, 3, true);
}

void drawFooter(const char *hint) {
  display.drawFastHLine(0, SCREEN_HEIGHT - 10, SCREEN_WIDTH, SSD1306_WHITE);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(4, SCREEN_HEIGHT - 8);
  display.print(hint);
}

void displayInfo(const String &title, const String &l1 = "", const String &l2 = "", const String &l3 = "") {
  display.clearDisplay();
  drawHeader(title);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(4, 20);
  display.println(l1);
  display.setCursor(4, 32);
  display.println(l2);
  display.setCursor(4, 44);
  display.println(l3);
  display.display();
}

void introScreen() {
  for (int p = 0; p <= 100; p += 4) {
    display.clearDisplay();
    u8g2_for_adafruit_gfx.begin(display);
    u8g2_for_adafruit_gfx.setFont(u8g2_font_adventurer_tr);
    u8g2_for_adafruit_gfx.setCursor(19, 30);
    u8g2_for_adafruit_gfx.print("BootJammer");
    display.drawRect(14, 42, 100, 6, SSD1306_WHITE);
    display.fillRect(16, 44, p, 2, SSD1306_WHITE);
    display.display();
    delay(16);
  }
}

void drawMenu() {
  display.clearDisplay();
  drawHeader("BootJammer");

  const int16_t rowTop = 18;
  const int16_t rowH = 15;
  const int16_t visibleTop = rowTop;
  const int16_t visibleBottom = SCREEN_HEIGHT - 2;

  for (int i = 0; i < NUM_MENU_ITEMS; i++) {
    if (i == (int)selectedMenuItem) continue;
    int16_t y = rowTop + (int16_t)(((float)i - menuScroll) * rowH);
    if (y < visibleTop - rowH || y > visibleBottom) continue;
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(8, y + 1);
    display.print(menuLabels[i]);
  }

  int16_t selY = rowTop + (int16_t)(((float)selectedMenuItem - menuScroll) * rowH);
  if (selY >= visibleTop - rowH && selY <= visibleBottom) {
    display.fillRoundRect(2, selY - 1, SCREEN_WIDTH - 12, 13, 3, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
    display.setCursor(8, selY + 1);
    display.print(menuLabels[selectedMenuItem]);
  }

  int16_t barH = (visibleBottom - visibleTop) * 3 / NUM_MENU_ITEMS;
  int16_t barY = visibleTop + (int16_t)((float)(visibleBottom - visibleTop - barH) * (menuScroll / (NUM_MENU_ITEMS - 1)));
  display.fillRect(SCREEN_WIDTH - 5, barY, 2, barH, SSD1306_WHITE);

  display.display();
}

bool menuStep() {
  float target = (float)selectedMenuItem;
  float d = target - menuScroll;
  if (fabsf(d) < 0.04f) {
    if (menuScroll != target) { menuScroll = target; return true; }
    return false;
  }
  menuScroll += d * 0.32f;
  return true;
}

bool initRadio() {
  spiBus.begin(NRF_SCK, NRF_MISO, NRF_MOSI, NRF_CSN);
  if (!radio.begin(&spiBus)) return false;

  radio.setAutoAck(false);
  radio.stopListening();
  radio.setRetries(0, 0);
  radio.setDataRate(RF24_2MBPS);
  radio.setCRCLength(RF24_CRC_DISABLED);
  radio.setPALevel(RF24_PA_MAX, true);
  if (!radio.isChipConnected()) return false;
  radio.startConstCarrier(RF24_PA_MAX, 45);
  return true;
}

void stopRadio() {
  radio.flush_tx();
  radio.stopConstCarrier();
  radio.powerDown();
}

inline void fastChannel(uint8_t ch) {
  spiBus.beginTransaction(SPISettings(10000000, MSBFIRST, SPI_MODE0));
  digitalWrite(NRF_CSN, LOW);
  spiBus.transfer(0x25);
  spiBus.transfer(ch & 0x7F);
  digitalWrite(NRF_CSN, HIGH);
  spiBus.endTransaction();
}

void buildWeightedTable(uint8_t lo, uint8_t hi, const uint8_t *hot, uint8_t hotN, uint8_t hotSharePct) {
  hopTableLen = 0;
  for (uint8_t c = lo; c <= hi && hopTableLen < HOP_TABLE_MAX; c++) {
    hopTable[hopTableLen++] = c;
  }
  if (hotN == 0 || hopTableLen == 0) return;

  uint16_t base = hopTableLen;
  uint16_t wantHot = (uint16_t)((uint32_t)base * hotSharePct / (100 - hotSharePct));
  uint16_t per = wantHot / hotN;

  for (uint8_t h = 0; h < hotN; h++) {
    for (uint16_t k = 0; k < per && hopTableLen < HOP_TABLE_MAX; k++) {
      hopTable[hopTableLen++] = hot[h];
    }
  }
}

void buildOnlyTable(const uint8_t *list, uint8_t n, uint8_t repeat) {
  hopTableLen = 0;
  for (uint8_t k = 0; k < repeat; k++) {
    for (uint8_t i = 0; i < n && hopTableLen < HOP_TABLE_MAX; i++) {
      hopTable[hopTableLen++] = list[i];
    }
  }
}

uint8_t pickFromTable() {
  return hopTable[fastRand() % hopTableLen];
}

void blinkTick(uint32_t &lastBlink, bool &ledState) {
  if (millis() - lastBlink > 28) {
    lastBlink = millis();
    ledState = !ledState;
    digitalWrite(LED_PIN, ledState ? HIGH : LOW);
  }
}

void drawJamScreen(const char *title, const char *strategy) {
  display.clearDisplay();
  drawHeader(title);

  for (int i = 0; i < 21; i++) {
    int16_t h = 3 + ((i * 7) % 13);
    display.fillRect(4 + i * 6, 34 - h / 2, 3, h, SSD1306_WHITE);
  }

  display.setTextSize(2);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(4, 16);
  display.print("JAM");

  display.setTextSize(1);
  display.setCursor(4, 40);
  display.print(strategy);

  drawFooter("BACK to stop");
  display.display();
}

void cwLoop(const char *title, const char *strategy, uint16_t dwellUs) {
  displayInfo(title, "Arming radio...", strategy);
  if (!initRadio()) {
    displayInfo(title, "RADIO NOT FOUND", "Check wiring", "BACK to exit");
    while (!backPressed() && !selectPressed()) yield();
    drawMenu();
    return;
  }
  waitReleaseBtn(btns[B_SELECT]);

  drawJamScreen(title, strategy);

  uint32_t lastBlink = 0;
  bool ledState = false;

  while (true) {
    fastChannel(pickFromTable());
    delayMicroseconds(dwellUs + (fastRand() % (dwellUs / 3 + 1)));
    blinkTick(lastBlink, ledState);
    if (backPressed() || selectPressed()) break;
  }

  digitalWrite(LED_PIN, LOW);
  stopRadio();
  waitReleaseBtn(btns[B_BACK]);
  drawMenu();
}

void floodLoop(const char *title, const char *strategy, uint8_t packets) {
  displayInfo(title, "Arming radio...", strategy);
  if (!initRadio()) {
    displayInfo(title, "RADIO NOT FOUND", "Check wiring", "BACK to exit");
    while (!backPressed() && !selectPressed()) yield();
    drawMenu();
    return;
  }

  radio.stopConstCarrier();
  radio.setAddressWidth(3);
  radio.setPayloadSize(32);
  radio.openWritingPipe(pipeAddr);
  radio.stopListening();
  radio.flush_tx();

  waitReleaseBtn(btns[B_SELECT]);
  drawJamScreen(title, strategy);

  uint32_t lastBlink = 0;
  bool ledState = false;

  while (true) {
    fastChannel(pickFromTable());

    for (uint8_t p = 0; p < packets; p++) {
      for (uint8_t i = 0; i < 32; i++) payload[i] = (uint8_t)fastRand();
      radio.writeFast(payload, 32);
    }
    delayMicroseconds(20 + (fastRand() % 40));

    blinkTick(lastBlink, ledState);
    if (backPressed() || selectPressed()) break;
  }

  digitalWrite(LED_PIN, LOW);
  stopRadio();
  waitReleaseBtn(btns[B_BACK]);
  drawMenu();
}

void modeBtBrute() {
  buildOnlyTable(bleAdv, 3, 85);
  cwLoop("BT Brute", "Adv trio, 180us", 180);
}

void modeWifiBrute() {
  buildWeightedTable(12, 72, wifiCenters, 3, 75);
  floodLoop("Wifi Brute", "Flood on 1/6/11", 3);
}

void modeDroneBrute() {
  buildWeightedTable(0, 125, nullptr, 0, 0);
  cwLoop("Drone Brute", "Full band sweep", 100);
}

void modeSplatter() {
  buildWeightedTable(0, 125, nullptr, 0, 0);
  cwLoop("Splatter", "Fast hop smear", 32);
}

void testRadios() {
  displayInfo("Test Radio", "Probing...");
  bool ok = initRadio();

  display.clearDisplay();
  drawHeader("Test Radio");
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(4, 20);
  display.print("Chip: ");
  display.println(ok ? "OK" : "NOT FOUND");
  display.setCursor(4, 34);
  display.println("PA: MAX   LNA: ON");
  display.setCursor(4, 48);
  display.println(ok ? "Ready to jam." : "Check wiring.");
  drawFooter("BACK to exit");
  display.display();

  while (!backPressed() && !selectPressed()) yield();
  stopRadio();
  waitReleaseBtn(btns[B_BACK]);
  drawMenu();
}

void executeSelectedMenuItem() {
  switch (selectedMenuItem) {
    case BT_BRUTE:    modeBtBrute();    break;
    case WIFI_BRUTE:  modeWifiBrute();  break;
    case DRONE_BRUTE: modeDroneBrute(); break;
    case SPLATTER:    modeSplatter();   break;
    case TEST_RADIOS: testRadios();     break;
    default: break;
  }
}

void handleMenu() {
  if (downPressed() && selectedMenuItem < NUM_MENU_ITEMS - 1) {
    selectedMenuItem = (MenuItem)((int)selectedMenuItem + 1);
  } else if (upPressed() && selectedMenuItem > 0) {
    selectedMenuItem = (MenuItem)((int)selectedMenuItem - 1);
  } else if (selectPressed()) {
    executeSelectedMenuItem();
  }
}

void setup() {
  Serial.begin(115200);
  rngState = esp_random() | 1;

  for (int i = 0; i < B_COUNT; i++) pinMode(btns[i].pin, INPUT_PULLUP);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(1000000);
  initDisplay();

  esp_bt_controller_deinit();
  esp_wifi_stop();
  esp_wifi_deinit();

  introScreen();
  delay(250);

  calibrateAllButtons();

  spiBus.begin(NRF_SCK, NRF_MISO, NRF_MOSI, NRF_CSN);
  initRadio();

  menuScroll = 0;
  drawMenu();
}

void loop() {
  if (menuStep()) {
    drawMenu();
    delay(9);
  }
  handleMenu();
  yield();
}
