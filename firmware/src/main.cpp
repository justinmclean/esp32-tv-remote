// TV remote for the M5Stack CoreS3 with an M5Stack IR Unit on Port A.
//
// A universal remote for the TVs it can see. It listens over Bluetooth and Wi-Fi for smart
// TVs nearby and lists them; tap one, then Power, Input, Back, Select, Vol -, Vol +, Mute or
// Captions. Power, Mute and Captions toggle, and Input steps to the next input, as on the TV's
// own remote.
//
// The codes are from Flipper-IRDB (CC0), in remote_codes.h, sent with the IRremote library.
//
// Serial: "shot" sends the screen to tools/screenshot.py; "tap X Y" touches it; "heard" lists
// the TVs found; "check" sends every code and prints what the unit's own receiver decoded;
// "ir" says whether the IR Unit is plugged in.

#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <WiFi.h>
#include <IRremote.hpp>
#include "remote_codes.h"

static const int IR_TX = 2;                         // Port A yellow wire: the unit's IR LED
static const int IR_RX = 1;                         // Port A white wire: the unit's IR receiver
static const int W = 240, H = 320;
static const uint16_t POWER_C = 0xB000, BUTTON_C = 0x0339, PICK = 0x18C3, GREY = 0x8410, DIM = 0x2104;
static const char *NAMES[NBUTTON] = {"Power", "Vol +", "Vol -", "Input", "Select", "Back", "Mute", "Captions"};

// ---- sending ----

static void send(const Code &c) {
  switch (c.proto) {
    case P_NONE: break;
    case P_NEC: IrSender.sendNEC(c.address, c.command, 0); break;
    case P_NECX: IrSender.sendOnkyo(c.address, c.command, 0); break;   // NEC with 16-bit address and command
    case P_SAMSUNG: IrSender.sendSamsung(c.address, c.command, 0); break;
    case P_SONY: IrSender.sendSony(c.address, c.command, 2, SIRCS_12_PROTOCOL); break;   // Sony sends it three times
    case P_KASEIKYO: IrSender.sendKaseikyo(c.address, c.command, 0, c.vendor); break;
    case P_RC5: IrSender.sendRC5(c.address, c.command, 0); break;
    case P_RC6: IrSender.sendRC6(c.address, c.command, 0); break;
  }
}

// ---- is the IR Unit plugged in? ----

// The unit's receiver holds its output high when idle. With a pull-down on the pin, a plugged-in
// unit still reads high and an empty Port A reads low. A burst of IR pulls the line low for a
// moment, so most samples high counts as plugged in.
static bool irPlugged = true;
static int irMillivolts = 0;                        // for "ir"

static void checkIr() {
  pinMode(IR_RX, INPUT_PULLDOWN);
  delayMicroseconds(300);
  int high = 0;
  for (int i = 0; i < 8; i++) { high += digitalRead(IR_RX); delayMicroseconds(100); }
  irMillivolts = analogReadMilliVolts(IR_RX);
  pinMode(IR_RX, INPUT);
  irPlugged = high >= 6;
}

static bool has(const Make &m, Button b) {
  for (int d = 0; d < m.n; d++)
    if (m.dev[d].b[b].proto != P_NONE) return true;
  return false;
}

// A button press: the code for each of the make's remotes, as different models use different ones.
static void press(const Make &m, Button b) {
  for (int d = 0; d < m.n; d++) {
    if (m.dev[d].b[b].proto == P_NONE) continue;
    send(m.dev[d].b[b]);
    delay(50);
  }
}

// ---- which make a name belongs to ----

static int findMake(const char *name) {
  for (int i = 0; i < NMAKE; i++)
    if (!strcasecmp(MAKES[i].name, name)) return i;
  return -1;
}

// Names TVs give themselves without the make's name in them.
static const struct { const char *tag, *make; } TAGS[] = {
    {"webOS", "LG"}, {"[LG]", "LG"}, {"BRAVIA", "Sony"}, {"VIERA", "Panasonic"},
    {"AQUOS", "Sharp"}, {"VIDAA", "Hisense"}, {"SmartCast", "Vizio"}, {"[TV]", "Samsung"},
};

// The make of a TV's Bluetooth or Wi-Fi Direct name, or -1 if it isn't a TV we have codes for.
static int makeOf(const std::string &n) {
  for (auto &t : TAGS)
    if (n.find(t.tag) != std::string::npos) return findMake(t.make);
  bool tv = false;
  int make = -1;
  char word[32];
  for (size_t i = 0; i < n.size();) {               // look at each word of the name
    size_t j = i;
    while (j < n.size() && isalnum((unsigned char)n[j])) j++;
    if (j > i && j - i < sizeof word) {
      memcpy(word, n.data() + i, j - i);
      word[j - i] = 0;
      if (!strcasecmp(word, "TV") || !strcasecmp(word, "Television")) tv = true;
      else if (make < 0) make = findMake(word);
    }
    i = j + 1;
  }
  return tv ? make : -1;
}

// ---- the TVs found ----

enum Via : uint8_t { BY_NAME, BY_LG_ID, BY_WIFI };  // how a TV was found
struct Tv { char id[40]; int make; Via via; char name[28]; int rssi; uint32_t at; };
static const int MAXTV = 16;
static Tv tvs[MAXTV];
static int ntv = 0;
static const uint32_t KEEP_FOR = 60000;              // forget a TV not heard for a minute
static SemaphoreHandle_t tvLock;                    // the Bluetooth task writes the list, the loop reads it

// Keeps only printable characters, so a garbled advert name can't upset the screen.
static void clean(char *out, size_t n, const char *in) {
  size_t k = 0;
  for (; *in && k + 1 < n; in++)
    if (*in >= 0x20 && *in < 0x7F) out[k++] = *in;
  out[k] = 0;
}

static void found(const char *id, int make, Via via, const char *name, int rssi) {
  xSemaphoreTake(tvLock, portMAX_DELAY);
  int i = 0;
  while (i < ntv && strcmp(tvs[i].id, id)) i++;
  if (i == ntv) {
    if (ntv < MAXTV) ntv++;
    else {                                          // full: reuse the one heard longest ago
      i = 0;
      for (int k = 1; k < ntv; k++) if (tvs[k].at < tvs[i].at) i = k;
    }
    snprintf(tvs[i].id, sizeof tvs[i].id, "%s", id);
    tvs[i].name[0] = 0;
  }
  tvs[i].make = make;
  tvs[i].via = via;
  if (name[0]) clean(tvs[i].name, sizeof tvs[i].name, name);
  tvs[i].rssi = rssi;
  tvs[i].at = millis();
  xSemaphoreGive(tvLock);
}

static bool live(const Tv &t) { return millis() - t.at < KEEP_FOR; }

static volatile uint32_t adverts = 0, lgAdverts = 0;  // for "ble": is the scan hearing anything?

class Heard : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *d) override {
    adverts = adverts + 1;
    std::string n = d->getName();
    int make = makeOf(n);
    Via via = BY_NAME;
    std::string m = d->getManufacturerData();
    if (m.size() >= 2 && (uint8_t)m[0] == 0xC4 && (uint8_t)m[1] == 0x00) lgAdverts = lgAdverts + 1;
    if (make < 0 && m.size() >= 2 && (uint8_t)m[0] == 0xC4 && (uint8_t)m[1] == 0x00) {   // LG's company ID
      make = findMake("LG");
      via = BY_LG_ID;
    }
    if (make < 0) return;
    // A private Bluetooth address changes every few minutes, so key those by what the TV says
    // instead; otherwise one TV would show up again each time it changed.
    char id[40];
    const NimBLEAddress &a = d->getAddress();
    if (a.isRpa()) snprintf(id, sizeof id, "rpa %d %s", make, n.c_str());
    else snprintf(id, sizeof id, "%s", a.toString().c_str());
    found(id, make, via, n.c_str(), d->getRSSI());
  }
  void onScanEnd(const NimBLEScanResults &, int) override { NimBLEDevice::getScan()->start(0, false, true); }
};

// Smart TVs with Wi-Fi Direct (for screen mirroring) broadcast a network name such as
// "DIRECT-xx-[LG] webOS TV" or "DIRECT-xx-[TV] Samsung Q60", which a plain scan sees.
static void checkWifi() {
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    int make = makeOf(s.c_str());
    if (make >= 0) found(WiFi.BSSIDstr(i).c_str(), make, BY_WIFI, s.c_str(), WiFi.RSSI(i));
  }
  WiFi.scanDelete();
  WiFi.scanNetworks(true);                          // start the next one; it runs in the background
}

// ---- the screen: the TVs found, then the buttons ----

static const int ROW_Y = 40, ROW_H = 36, LINES = 2, STATUS_Y = 134;
static const int BTN_ROWS = 4, BTN_W = 104, BTN_H = 34, BTN_X[2] = {12, 124}, BTN_Y[BTN_ROWS] = {156, 196, 236, 276};
static const Button LAYOUT[BTN_ROWS][2] = {
    {B_POWER, B_INPUT}, {B_BACK, B_SELECT}, {B_VOL_DOWN, B_VOL_UP}, {B_MUTE, B_CAPTIONS}};
static M5Canvas frame(&M5.Display);                // drawn off screen, then pushed in one go

static Tv shown[MAXTV];                            // the live TVs, in the order they were found
static int nShown = 0;
static char picked[40] = "";                       // the id of the TV the buttons control
static char status[48] = "";

// The TV the buttons control: the one tapped, or the loudest if none was or it has gone.
static int pickedRow() {
  int loudest = -1;
  for (int i = 0; i < nShown; i++) {
    if (!strcmp(shown[i].id, picked)) return i;
    if (loudest < 0 || shown[i].rssi > shown[loudest].rssi) loudest = i;
  }
  return loudest;
}

static void refresh() {
  xSemaphoreTake(tvLock, portMAX_DELAY);
  nShown = 0;
  for (int i = 0; i < ntv; i++) if (live(tvs[i])) shown[nShown++] = tvs[i];
  xSemaphoreGive(tvLock);
}

static void draw() {
  refresh();
  int p = pickedRow();
  frame.fillScreen(TFT_BLACK);
  frame.setTextDatum(top_center);
  frame.setFont(&fonts::FreeSansBold12pt7b);
  frame.setTextColor(TFT_WHITE);
  frame.drawString("TV remote", W / 2, 6);

  char s[48];
  for (int r = 0; r < nShown && r < LINES; r++) {
    const Tv &t = shown[r];
    int y = ROW_Y + r * ROW_H;
    if (r == p) frame.fillRoundRect(2, y - 3, W - 4, ROW_H - 2, 6, PICK);
    frame.setFont(&fonts::FreeSans9pt7b);
    frame.setTextDatum(top_left);
    frame.setTextColor(TFT_YELLOW);
    snprintf(s, sizeof s, t.via == BY_LG_ID ? "%s" : "%s TV", MAKES[t.make].name);
    frame.drawString(s, 8, y);
    frame.setFont(&fonts::Font2);
    frame.setTextColor(GREY);
    static const char *VIA[] = {"Bluetooth", "Bluetooth ID", "Wi-Fi"};
    snprintf(s, sizeof s, "%s, %d dBm", VIA[t.via], t.rssi);
    frame.drawString(s, 8, y + 18);
  }
  frame.setTextDatum(top_center);
  frame.setFont(&fonts::Font2);
  frame.setTextColor(GREY);
  if (nShown > LINES) { snprintf(s, sizeof s, "and %d more", nShown - LINES); frame.drawString(s, W / 2, ROW_Y + LINES * ROW_H); }
  if (!nShown) frame.drawString("Looking for TVs nearby", W / 2, ROW_Y + 6);

  if (!irPlugged) {
    frame.setTextColor(TFT_ORANGE);
    frame.drawString("Plug the IR Unit into Port A", W / 2, STATUS_Y);
  } else if (p >= 0) {
    frame.setTextColor(status[0] ? TFT_WHITE : GREY);
    frame.drawString(status[0] ? status : (nShown > 1 ? "Tap a TV to control it" : ""), W / 2, STATUS_Y);
  }

  frame.setTextDatum(middle_center);
  frame.setFont(&fonts::FreeSansBold12pt7b);
  for (int r = 0; r < BTN_ROWS; r++)
    for (int c = 0; c < 2; c++) {
      Button b = LAYOUT[r][c];
      bool on = irPlugged && p >= 0 && has(MAKES[shown[p].make], b);
      frame.fillRoundRect(BTN_X[c], BTN_Y[r], BTN_W, BTN_H, 10, on ? (b == B_POWER ? POWER_C : BUTTON_C) : DIM);
      frame.setTextColor(on ? TFT_WHITE : GREY);
      frame.setFont(&fonts::FreeSansBold12pt7b);
      if (frame.textWidth(NAMES[b]) > BTN_W - 8) frame.setFont(&fonts::FreeSansBold9pt7b);   // "Captions"
      frame.drawString(NAMES[b], BTN_X[c] + BTN_W / 2, BTN_Y[r] + BTN_H / 2 + 1);
    }
  frame.pushSprite(0, 0);                          // the whole frame at once, so nothing flickers
}

static void tapped(int x, int y) {
  int p = pickedRow();
  for (int r = 0; r < nShown && r < LINES; r++)
    if (y >= ROW_Y + r * ROW_H - 3 && y < ROW_Y + (r + 1) * ROW_H - 3) {
      snprintf(picked, sizeof picked, "%s", shown[r].id);
      status[0] = 0;
      return;
    }
  if (p < 0 || !irPlugged) return;
  const Make &m = MAKES[shown[p].make];
  for (int r = 0; r < BTN_ROWS; r++)
    for (int c = 0; c < 2; c++)
      if (x >= BTN_X[c] && x < BTN_X[c] + BTN_W && y >= BTN_Y[r] && y < BTN_Y[r] + BTN_H) {
        Button b = LAYOUT[r][c];
        if (!has(m, b)) return;
        press(m, b);
        snprintf(status, sizeof status, "Sent %s to %s", NAMES[b], m.name);
      }
}

// ---- serial, for screenshots and testing ----

static int fakeX = -1, fakeY = -1;

// Sends every code, or one make's with "check <make>", and prints what the receiver decoded.
// For a code it couldn't name, it also prints the on/off times it saw.
static void check(const char *only) {
  static const char *PROTO[] = {"", "NEC", "NECX", "Samsung", "Sony", "Kaseikyo", "RC5", "RC6"};
  for (int m = 0; m < NMAKE; m++)
    if (!*only || !strcasecmp(only, MAKES[m].name))
    for (int d = 0; d < MAKES[m].n; d++)
      for (int b = 0; b < NBUTTON; b++) {
        const Code &c = MAKES[m].dev[d].b[b];
        if (c.proto == P_NONE) continue;
        send(c);
        delay(150);
        Serial.printf("%s %d %s: sent %s 0x%X 0x%X, got ", MAKES[m].name, d + 1, NAMES[b], PROTO[c.proto], c.address, c.command);
        if (IrReceiver.decode()) {
          IrReceiver.printIRResultShort(&Serial);
          if (IrReceiver.decodedIRData.protocol == UNKNOWN || IrReceiver.decodedIRData.protocol == PULSE_WIDTH)
            IrReceiver.printIRResultRawFormatted(&Serial, true);
          IrReceiver.resume();
        } else Serial.println("nothing");
      }
  Serial.println("check done");
}

static void serial() {
  static char line[24];
  static int len;
  while (Serial.available()) {
    char c = Serial.read();
    if (c != '\n' && c != '\r') { if (len < 23) line[len++] = c; continue; }
    line[len] = 0;
    len = 0;
    if (!strcmp(line, "shot")) {
      static uint16_t row[W];
      Serial.printf("SHOT %d %d\n", W, H);
      for (int y = 0; y < H; y++) {
        M5.Display.readRect(0, y, W, 1, row);
        Serial.write((const uint8_t *)row, W * 2);
      }
      Serial.flush();
    }
    if (!strncmp(line, "tap ", 4)) sscanf(line + 4, "%d %d", &fakeX, &fakeY);
    if (!strcmp(line, "heard")) {
      xSemaphoreTake(tvLock, portMAX_DELAY);
      for (int i = 0; i < ntv; i++)
        Serial.printf("%s  %s  \"%s\"  %d dBm  %u s ago\n", tvs[i].id, MAKES[tvs[i].make].name, tvs[i].name, tvs[i].rssi, (unsigned)((millis() - tvs[i].at) / 1000));
      xSemaphoreGive(tvLock);
    }
    if (!strcmp(line, "ir")) Serial.printf("ir unit %s, %d mV with pull-down\n", irPlugged ? "plugged in" : "missing", irMillivolts);
    if (!strcmp(line, "ble")) Serial.printf("adverts %u, with LG's ID %u\n", (unsigned)adverts, (unsigned)lgAdverts);
    if (!strcmp(line, "check")) check("");
    if (!strncmp(line, "check ", 6)) check(line + 6);
  }
}

void setup() {
  M5.begin();
  Serial.begin(115200);
  M5.Display.setRotation(1);                        // portrait, as the other CoreS3 apps
  tvLock = xSemaphoreCreateMutex();
  IrSender.begin(IR_TX);
  IrReceiver.begin(IR_RX);                          // used by "check" and to see the unit is there
  checkIr();

  NimBLEDevice::init("");
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(new Heard(), true);
  scan->setMaxResults(0);                           // callbacks only: a scan that never ends would otherwise keep every result
  scan->setActiveScan(false);
  scan->setInterval(100);
  scan->setWindow(100);
  scan->start(0, false, true);
  WiFi.mode(WIFI_STA);
  WiFi.scanNetworks(true);
  frame.setPsram(true);
  frame.createSprite(W, H);
  draw();
}

void loop() {
  M5.update();
  serial();
  int x = -1, y = -1;
  auto t = M5.Touch.getDetail();
  if (t.wasClicked()) { x = t.x; y = t.y; }
  if (fakeX >= 0) { x = fakeX; y = fakeY; fakeX = -1; }
  if (x >= 0) {
    tapped(x, y);
    draw();
  }
  checkWifi();
  static uint32_t last;
  if (millis() - last > 1000) {                     // keep the list current
    last = millis();
    checkIr();
    draw();
  }
  delay(10);
}
