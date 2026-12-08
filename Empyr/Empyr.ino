/*
  Empyr - Step 2: One town
  ------------------------
  The first playable version: one tile, one town.

  How to play
  - Left / right buttons (or a tap) select a plot.
  - Middle button, or tapping the selected plot again, opens the build
    menu on an empty plot, or shows what a building is doing.
  - Time passes on its own: one tick per second.
  - Farms make food, lumber camps make materials, libraries make
    knowledge. Each needs one worker. People eat food; with spare food
    the town grows, up to its housing limit. Houses raise that limit.
  - A "z" in a building's corner means it has no worker.

  Wireless updates
  - First start: the board makes a Wi-Fi network called EMPYR-SETUP.
    Join it from a phone and pick your home Wi-Fi.
  - After that, open http://empyr.local on a phone on the same Wi-Fi to
    install new versions.
  - Hold the right button (GPIO 4) while plugging in to forget the
    saved Wi-Fi.

  Board:   Waveshare ESP32-S3-Touch-LCD-1.54
  Library: "GFX Library for Arduino" by Moon On Our Nation (v1.6.0)
  Partition scheme: "16M Flash (3MB APP/9.9MB FATFS)"
  Buttons: left = GPIO 0, middle = GPIO 5, right = GPIO 4.
*/

#include <Arduino_GFX_Library.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include <HTTPUpdate.h>
#include "sprites.h"

#define EMPYR_VERSION "0.5.1"

// ---------- Board pins ----------
#define PIN_LCD_DC    45
#define PIN_LCD_CS    21
#define PIN_LCD_SCK   38
#define PIN_LCD_MOSI  39
#define PIN_LCD_RST   40
#define PIN_LCD_BL    46

#define PIN_BTN_LEFT   0
#define PIN_BTN_MIDDLE 5
#define PIN_BTN_RIGHT  4
#define PIN_BTN_PLUS   PIN_BTN_RIGHT  // name used by the Wi-Fi code

#define PIN_BAT_HOLD   2   // keeps the board on when running from a battery

#define PIN_I2C_SDA   42
#define PIN_I2C_SCL   41
#define PIN_TP_RST    47
#define TOUCH_ADDR    0x15 // CST816S touch chip

Arduino_DataBus *bus = new Arduino_ESP32SPI(PIN_LCD_DC, PIN_LCD_CS, PIN_LCD_SCK, PIN_LCD_MOSI, -1);
Arduino_GFX *gfx = new Arduino_ST7789(bus, PIN_LCD_RST, 0 /* rotation */, true /* IPS */, 240, 240);

// ---------- Look ----------
const uint16_t INK = 0xEF3A;  // #e9e4d4, off-white
const uint16_t BG  = 0x0861;  // #0e0e0c, near black
const uint16_t SEL = 0xFE87;  // #ffd23f, yellow for the selected plot
const int PX = 3;             // one art pixel = 3 x 3 screen pixels

// Layout in art pixels: an 8-pixel status bar, then a 5 x 5 grid of
// 12 x 12 plots with a 3-pixel gap between them (15 from one plot to the next).
const int GRID_X = 4;
const int GRID_Y = 8;
const int PLOT = 12;
const int PITCH = 15;
const int GRID_N = 5;
const int CELLS = GRID_N * GRID_N;
const int TOWN_PLOT = 2 * GRID_N + 2;  // middle of the grid

// ---------- Game rules ----------
// Everything below is in hundredths, so 50 means 0.5 per tick.
enum Terrain { T_GRASS, T_RIVER, T_FOREST, T_HILLS, T_MOUNTAIN };
enum Building { B_NONE, B_TOWN, B_HOUSE, B_FARM, B_LUMBER, B_LIBRARY };

const char *TERRAIN_NAMES[] = {"GRASSLAND", "RIVER", "FOREST", "HILLS", "MOUNTAIN"};
const char *BUILDING_NAMES[] = {"", "TOWN CENTER", "HOUSE", "FARM", "LUMBER CAMP", "LIBRARY"};
const char *BUILDING_SHORT[] = {"", "TOWN", "HOUSE", "FARM", "CAMP", "LIBRARY"};
const int BUILD_COST[] = {0, 0, 15, 10, 8, 25};       // materials
const int BUILD_TICKS[] = {0, 0, 12, 8, 8, 16};       // ticks with a worker on it

const unsigned long TICK_MS = 1000;   // one tick per second for now
const long FOOD_PER_FARM = 50;        // on grassland
const long FOOD_PER_RIVER_FARM = 80;
const long MATERIALS_PER_CAMP = 20;
const long KNOWLEDGE_PER_LIBRARY = 20;
const long TOWN_FOOD = 10, TOWN_MATERIALS = 5, TOWN_KNOWLEDGE = 5;
const long FOOD_EATEN_PER_PERSON = 10;
const long FOOD_TO_GROW = 2000;       // need 20 food stored to grow
const long FOOD_COST_OF_PERSON = 1000;
const int TICKS_TO_GROW = 15;
const int TICKS_TO_STARVE = 20;
const int BASE_HOUSING = 5, HOUSING_PER_HOUSE = 4;

const uint8_t START_TERRAIN[GRID_N][GRID_N] = {
  {T_FOREST, T_FOREST, T_GRASS, T_HILLS, T_MOUNTAIN},
  {T_FOREST, T_GRASS,  T_GRASS, T_GRASS, T_HILLS},
  {T_GRASS,  T_GRASS,  T_GRASS, T_GRASS, T_GRASS},
  {T_RIVER,  T_GRASS,  T_GRASS, T_GRASS, T_FOREST},
  {T_RIVER,  T_RIVER,  T_GRASS, T_FOREST, T_FOREST},
};

// ---------- Game state ----------
struct Plot {
  uint8_t terrain;
  uint8_t building;
  uint8_t progress;   // construction ticks done
  bool built;
  bool worked;        // has a worker this tick
};

Plot plots[CELLS];
long food, materials, knowledge;  // hundredths
int people;
int growCounter = 0, starveCounter = 0;
unsigned long lastTick = 0;
unsigned long tickCount = 0;

// ---------- Screen state ----------
int selected = TOWN_PLOT;         // plot index (row * GRID_N + col)
unsigned long messageUntil = 0;   // when a status-bar message expires

// Build menu
bool menuOpen = false;
int menuItems[5];   // building kinds, -1 = cancel
int menuCount = 0;
int menuIndex = 0;
const int MENU_X = 12, MENU_Y = 84, MENU_W = 216, MENU_ROW = 24;

// Buttons pull their pin LOW when pressed. (Declared up here so Arduino
// knows the Button type before any function uses it.)
struct Button {
  int pin;
  bool wasDown;
  unsigned long changedAt;
};
Button buttons[3] = {{PIN_BTN_LEFT, false, 0}, {PIN_BTN_MIDDLE, false, 0}, {PIN_BTN_RIGHT, false, 0}};
bool wasTouching = false;

// ---------- Drawing ----------
// Draw a sprite: each run of '#' in a row becomes one filled rectangle.
void blit(const char *const rows[], int height, int ox, int oy, uint16_t color = INK) {
  for (int y = 0; y < height; y++) {
    const char *row = rows[y];
    int len = strlen(row);
    int x = 0;
    while (x < len) {
      if (row[x] == '#') {
        int w = 0;
        while (x + w < len && row[x + w] == '#') w++;
        gfx->fillRect((ox + x) * PX, (oy + y) * PX, w * PX, PX, color);
        x += w;
      } else {
        x++;
      }
    }
  }
}

void drawNumber(long value, int ox, int oy) {
  if (value < 0) value = 0;
  if (value > 999) value = 999;
  char text[6];
  snprintf(text, sizeof(text), "%ld", value);
  for (int i = 0; text[i]; i++) blit(DIGITS[text[i] - '0'], 5, ox + i * 4, oy);
}

void drawStatusBar() {
  gfx->fillRect(0, 0, 240, 7 * PX, BG);
  blit(I_FOOD, 5, 4, 1);       drawNumber(food / 100, 10, 1);
  blit(I_MATERIALS, 5, 23, 1); drawNumber(materials / 100, 29, 1);
  blit(I_KNOWLEDGE, 5, 42, 1); drawNumber(knowledge / 100, 48, 1);
  blit(I_PEOPLE, 5, 61, 1);    drawNumber(people, 67, 1);
}

void showMessage(const char *text, unsigned long ms = 1500) {
  gfx->fillRect(0, 0, 240, 7 * PX, BG);
  gfx->setTextSize(2);
  gfx->setTextColor(INK);
  gfx->setCursor(12, 3);
  gfx->print(text);
  messageUntil = millis() + ms;
}

const char *const *buildingSprite(int kind) {
  switch (kind) {
    case B_TOWN: return S_TOWN;
    case B_HOUSE: return S_HOUSE;
    case B_FARM: return S_FARM;
    case B_LUMBER: return S_LUMBER;
    case B_LIBRARY: return S_LIBRARY;
  }
  return S_GRASS;
}

const char *const *terrainSprite(int terrain) {
  switch (terrain) {
    case T_RIVER: return S_RIVER;
    case T_FOREST: return S_FOREST;
    case T_HILLS: return S_HILLS;
    case T_MOUNTAIN: return S_MOUNTAIN;
  }
  return S_GRASS;
}

bool needsWorker(int kind) {
  return kind == B_FARM || kind == B_LUMBER || kind == B_LIBRARY;
}

void drawPlot(int index) {
  if (menuOpen) return;  // the menu covers the map
  Plot &p = plots[index];
  int ox = GRID_X + (index % GRID_N) * PITCH;
  int oy = GRID_Y + (index / GRID_N) * PITCH;
  gfx->fillRect(ox * PX, oy * PX, PLOT * PX, PLOT * PX, BG);
  if (p.building == B_NONE) {
    blit(terrainSprite(p.terrain), 12, ox, oy);
  } else if (!p.built) {
    blit(S_SCAFFOLD, 12, ox, oy);
    int done = p.progress * 10 / BUILD_TICKS[p.building];  // 0..10 art pixels
    gfx->fillRect((ox + 1) * PX, (oy + 11) * PX, done * PX, PX, INK);
  } else {
    blit(buildingSprite(p.building), 12, ox, oy);
    if (needsWorker(p.building) && !p.worked) blit(S_IDLE, 12, ox, oy);
  }
  if (index == selected) blit(S_BRACKET, 12, ox, oy, SEL);
}

void selectPlot(int index) {
  int old = selected;
  selected = index;
  drawPlot(old);
  drawPlot(selected);
}

void drawEverything() {
  gfx->fillScreen(BG);
  drawStatusBar();
  for (int x = 4; x < 76; x += 2) gfx->fillRect(x * PX, 7 * PX, PX, PX, INK);  // dotted line
  for (int i = 0; i < CELLS; i++) drawPlot(i);
}

// ---------- Game ----------
void newGame() {
  for (int i = 0; i < CELLS; i++) {
    plots[i] = {START_TERRAIN[i / GRID_N][i % GRID_N], B_NONE, 0, false, false};
  }
  plots[TOWN_PLOT].building = B_TOWN;
  plots[TOWN_PLOT].built = true;
  food = 2000;
  materials = 1500;
  knowledge = 0;
  people = 3;
  growCounter = starveCounter = 0;
  tickCount = 0;
}

int housing() {
  int houses = 0;
  for (auto &p : plots) {
    if (p.building == B_HOUSE && p.built) houses++;
  }
  return BASE_HOUSING + houses * HOUSING_PER_HOUSE;
}

// Hands out workers: farms first, then building sites, then camps, then
// libraries. Returns how many people are left idle.
int assignWorkers() {
  int free = people;
  for (auto &p : plots) p.worked = false;
  // Order of who gets a worker first.
  for (int pass = 0; pass < 4; pass++) {
    for (auto &p : plots) {
      if (free == 0) return 0;
      bool wants = false;
      if (pass == 0) wants = p.built && p.building == B_FARM;
      if (pass == 1) wants = p.building != B_NONE && !p.built;
      if (pass == 2) wants = p.built && p.building == B_LUMBER;
      if (pass == 3) wants = p.built && p.building == B_LIBRARY;
      if (wants) {
        p.worked = true;
        free--;
      }
    }
  }
  return free;
}

void gameTick() {
  tickCount++;
  bool wasWorked[CELLS];
  for (int i = 0; i < CELLS; i++) wasWorked[i] = plots[i].worked;
  assignWorkers();

  food += TOWN_FOOD;
  materials += TOWN_MATERIALS;
  knowledge += TOWN_KNOWLEDGE;

  for (int i = 0; i < CELLS; i++) {
    Plot &p = plots[i];
    if (!p.worked) continue;
    if (!p.built) {
      p.progress++;
      if (p.progress >= BUILD_TICKS[p.building]) {
        p.built = true;
        char text[24];
        snprintf(text, sizeof(text), "%s BUILT", BUILDING_SHORT[p.building]);
        showMessage(text);
      }
      drawPlot(i);
      continue;
    }
    if (p.building == B_FARM) food += (p.terrain == T_RIVER) ? FOOD_PER_RIVER_FARM : FOOD_PER_FARM;
    if (p.building == B_LUMBER) materials += MATERIALS_PER_CAMP;
    if (p.building == B_LIBRARY) knowledge += KNOWLEDGE_PER_LIBRARY;
  }
  for (int i = 0; i < CELLS; i++) {
    if (plots[i].worked != wasWorked[i]) drawPlot(i);
  }

  food -= people * FOOD_EATEN_PER_PERSON;

  if (food <= 0) {
    food = 0;
    growCounter = 0;
    if (++starveCounter >= TICKS_TO_STARVE && people > 1) {
      people--;
      starveCounter = 0;
      showMessage("STARVING! -1", 2500);
    }
  } else {
    starveCounter = 0;
    if (food >= FOOD_TO_GROW && people < housing()) {
      if (++growCounter >= TICKS_TO_GROW) {
        people++;
        food -= FOOD_COST_OF_PERSON;
        growCounter = 0;
        showMessage("+1 PERSON");
      }
    } else {
      growCounter = 0;
    }
  }

  if (!messageUntil) drawStatusBar();
}

// ---------- Build menu ----------
bool canBuildOn(int kind, int terrain) {
  if (kind == B_FARM) return terrain == T_GRASS || terrain == T_RIVER;
  if (kind == B_LUMBER) return terrain == T_FOREST;
  if (kind == B_HOUSE || kind == B_LIBRARY) return terrain == T_GRASS;
  return false;
}

void drawMenu() {
  gfx->fillRect(MENU_X - 4, MENU_Y - 4, MENU_W + 8, 24 + menuCount * MENU_ROW + 12, BG);
  gfx->drawRect(MENU_X - 4, MENU_Y - 4, MENU_W + 8, 24 + menuCount * MENU_ROW + 12, INK);
  gfx->drawRect(MENU_X - 2, MENU_Y - 2, MENU_W + 4, 24 + menuCount * MENU_ROW + 8, INK);
  gfx->setTextSize(2);
  gfx->setTextColor(INK);
  gfx->setCursor(MENU_X + 6, MENU_Y + 4);
  gfx->print("BUILD   MATERIALS");
  for (int i = 0; i < menuCount; i++) {
    int y = MENU_Y + 24 + i * MENU_ROW;
    bool on = (i == menuIndex);
    gfx->fillRect(MENU_X, y, MENU_W, MENU_ROW - 2, on ? INK : BG);
    gfx->setTextColor(on ? BG : INK);
    gfx->setCursor(MENU_X + 6, y + 3);
    int kind = menuItems[i];
    if (kind < 0) {
      gfx->print("CANCEL");
    } else {
      char text[24];
      snprintf(text, sizeof(text), "%-12s%4d", BUILDING_NAMES[kind], BUILD_COST[kind]);
      gfx->print(text);
    }
  }
}

void closeMenu() {
  menuOpen = false;
  drawEverything();
}

void openMenuOrInfo() {
  Plot &p = plots[selected];
  char text[24];
  if (p.building != B_NONE && !p.built) {
    snprintf(text, sizeof(text), "BUILDING %d%%", p.progress * 100 / BUILD_TICKS[p.building]);
    showMessage(text, 2000);
    return;
  }
  if (p.building == B_TOWN) {
    snprintf(text, sizeof(text), "PEOPLE %d/%d", people, housing());
    showMessage(text, 2500);
    return;
  }
  if (p.building == B_HOUSE) {
    snprintf(text, sizeof(text), "HOUSE: ROOM +%d", HOUSING_PER_HOUSE);
    showMessage(text, 2000);
    return;
  }
  if (p.building != B_NONE) {
    snprintf(text, sizeof(text), "%s: %s", BUILDING_SHORT[p.building], p.worked ? "WORKING" : "NO WORKER");
    showMessage(text, 2000);
    return;
  }
  menuCount = 0;
  const int order[] = {B_FARM, B_LUMBER, B_HOUSE, B_LIBRARY};
  for (int kind : order) {
    if (canBuildOn(kind, p.terrain)) menuItems[menuCount++] = kind;
  }
  if (menuCount == 0) {
    showMessage("CAN'T BUILD HERE");
    return;
  }
  menuItems[menuCount++] = -1;  // cancel
  menuIndex = 0;
  menuOpen = true;
  drawMenu();
}

void confirmMenu() {
  int kind = menuItems[menuIndex];
  if (kind < 0) {
    closeMenu();
    return;
  }
  if (materials < BUILD_COST[kind] * 100L) {
    char text[24];
    snprintf(text, sizeof(text), "NEED %d MATERIALS", BUILD_COST[kind]);
    closeMenu();
    showMessage(text, 2000);
    return;
  }
  materials -= BUILD_COST[kind] * 100L;
  Plot &p = plots[selected];
  p.building = kind;
  p.built = false;
  p.progress = 0;
  closeMenu();
  showMessage("BUILDING...");
}

// ---------- Inputs ----------
// Returns true once per press (buttons pull the pin LOW).
bool pressed(Button &b) {
  bool down = digitalRead(b.pin) == LOW;
  if (down != b.wasDown && millis() - b.changedAt > 30) {
    b.wasDown = down;
    b.changedAt = millis();
    return down;
  }
  return false;
}

// Reads one touch point (CST816S). Returns false when nothing is touching.
bool readTouch(int &x, int &y) {
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0) return false;  // chip asleep = no touch
  if (Wire.requestFrom((uint8_t)TOUCH_ADDR, (uint8_t)5) != 5) return false;
  uint8_t fingers = Wire.read();
  uint8_t xh = Wire.read(), xl = Wire.read(), yh = Wire.read(), yl = Wire.read();
  if (fingers == 0) return false;
  x = ((xh & 0x0F) << 8) | xl;
  y = ((yh & 0x0F) << 8) | yl;
  return true;
}

// ---------- Wi-Fi and wireless updates ----------
const char *SETUP_SSID = "EMPYR-SETUP";
const char *SETUP_PASS = "empyrgame";  // Wi-Fi passwords need at least 8 characters

Preferences prefs;
WebServer server(80);
DNSServer dns;
bool setupMode = false;            // true while the EMPYR-SETUP network is up
bool setupScreen = false;          // true while the setup instructions are on screen
bool pendingOnlineUpdate = false;  // set by the web page, run from loop()
String updateUrl;
String networkButtons;           // nearby networks, as tappable buttons
String lastWifiError;            // why joining the saved Wi-Fi failed, if it did
const char *lastWifiErrorShort = "";
size_t uploadTotal = 0;

String htmlEscape(const String &text) {
  String out = text;
  out.replace("&", "&amp;");
  out.replace("<", "&lt;");
  out.replace(">", "&gt;");
  out.replace("'", "&#39;");
  out.replace("\"", "&quot;");
  return out;
}

String page(const String &title, const String &body) {
  return String("<!doctype html><html><head><meta charset='utf-8'>"
                "<meta name='viewport' content='width=device-width,initial-scale=1'><title>") + title +
         "</title><style>body{font-family:system-ui,sans-serif;background:#141412;color:#e9e4d4;"
         "max-width:480px;margin:0 auto;padding:24px}h1{font-size:28px}h2{font-size:18px;margin-top:28px}"
         "p,label{line-height:1.5;color:#c9c4b6}input,button{font-size:17px;padding:12px;width:100%;"
         "box-sizing:border-box;margin:6px 0 14px;border-radius:8px;border:1px solid #555;"
         "background:#1f1f1c;color:#e9e4d4}button{background:#e9e4d4;color:#141412;font-weight:600}"
         "a{color:#e9e4d4}.net{background:#1f1f1c;color:#e9e4d4;font-weight:400;text-align:left;margin:4px 0}"
         ".warn{border:1px solid #e9e4d4;border-radius:8px;padding:12px;color:#e9e4d4}</style></head><body><h1>" + title + "</h1>" + body + "</body></html>";
}

// A bar across the status bar, for update progress.
void drawProgress(size_t done, size_t total) {
  if (total == 0) return;
  if (done > total) done = total;
  int w = (int)(216ULL * done / total);
  gfx->drawRect(12, 4, 216, 12, INK);
  gfx->fillRect(12, 4, w, 12, INK);
}

void drawSetupScreen() {
  setupScreen = true;
  gfx->fillScreen(BG);
  gfx->setTextColor(INK);
  gfx->setTextSize(2);
  const char *lines[] = {"WI-FI SETUP", lastWifiErrorShort, "1 JOIN WI-FI", "  EMPYR-SETUP", "2 PASSWORD",
                         "  empyrgame", "3 OPEN", "  192.168.4.1", "", "ANY BUTTON: PLAY"};
  for (int i = 0; i < 10; i++) {
    gfx->setCursor(12, 20 + i * 20);
    gfx->print(lines[i]);
  }
}

// --- Pages while the board is its own EMPYR-SETUP network ---
void handleUploadChunk();  // defined further down; used in setup mode too
void handleUploadDone();

void handleSetupPage() {
  String body;
  if (lastWifiError.length() > 0) {
    body += "<p class='warn'>" + htmlEscape(lastWifiError) + "</p>";
  }
  body += String("<p>Pick the Wi-Fi network Empyr should join. Your phone must be on the same one ") +
          "to install updates later. Empyr only works with 2.4 GHz Wi-Fi.</p>";
  if (networkButtons.length() > 0) {
    body += "<h2>Nearby networks</h2><p>Tap one to fill in its name.</p>" + networkButtons;
  }
  body += String("<form method='post' action='/save'>") +
          "<label>Wi-Fi name</label><input id='ssid' name='ssid' required autocapitalize='none' autocorrect='off'>" +
          "<label>Wi-Fi password</label><input name='pass' type='password' autocapitalize='none' autocorrect='off'>" +
          "<button>Save and restart</button></form>" +
          "<h2>Install an update from a file</h2>" +
          "<form method='post' action='/upload' enctype='multipart/form-data'>" +
          "<input type='file' name='firmware' accept='.bin' required><button>Install file</button></form>";
  server.send(200, "text/html", page("Empyr Wi-Fi", body));
}

void handleSave() {
  String ssid = server.arg("ssid");
  prefs.putString("ssid", ssid);
  prefs.putString("pass", server.arg("pass"));
  server.send(200, "text/html", page("Saved",
              "<p>Empyr is restarting and will join <b>" + htmlEscape(ssid) + "</b>. "
              "Switch your phone back to that Wi-Fi, then open <a href='http://empyr.local'>empyr.local</a>.</p>"));
  delay(1500);
  ESP.restart();
}

void startSetupPortal() {
  setupMode = true;
  WiFi.disconnect();
  WiFi.mode(WIFI_AP_STA);
  int found = WiFi.scanNetworks();
  networkButtons = "";
  String seen = "\n";
  for (int i = 0, shown = 0; i < found && shown < 15; i++) {
    String name = WiFi.SSID(i);
    if (name.length() == 0 || seen.indexOf("\n" + name + "\n") >= 0) continue;  // hidden or repeated
    seen += name + "\n";
    networkButtons += "<button type='button' class='net' data-n='" + htmlEscape(name) +
                      "' onclick=\"document.getElementById('ssid').value=this.dataset.n\">" +
                      htmlEscape(name) + "</button>";
    shown++;
  }
  Serial.printf("Setup mode: found %d networks\n", found);
  WiFi.softAP(SETUP_SSID, SETUP_PASS);
  dns.start(53, "*", WiFi.softAPIP());  // sends every web address to this board
  server.on("/", HTTP_GET, handleSetupPage);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/upload", HTTP_POST, handleUploadDone, handleUploadChunk);
  server.onNotFound([]() {
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
  });
  server.begin();
  drawSetupScreen();
  Serial.println("Setup mode: join EMPYR-SETUP and open 192.168.4.1");
}

// --- Pages once the board is on your Wi-Fi ---
void handleHome() {
  String body = String("<p>Version ") + EMPYR_VERSION + ", on Wi-Fi " + htmlEscape(WiFi.SSID()) + ".</p>" +
                "<h2>Install the latest version</h2>" +
                "<form method='post' action='/update-online'>" +
                "<label>Update address</label>" +
                "<input name='url' type='url' required placeholder='https://github.com/.../empyr.bin' value='" +
                htmlEscape(updateUrl) + "'><button>Install from update address</button></form>" +
                "<h2>Install from a file</h2>" +
                "<form method='post' action='/upload' enctype='multipart/form-data'>" +
                "<input type='file' name='firmware' accept='.bin' required><button>Install file</button></form>" +
                "<p>Watch the board's screen for progress. It restarts by itself when it's done.</p>";
  server.send(200, "text/html", page("Empyr", body));
}

void handleOnlineUpdate() {
  updateUrl = server.arg("url");
  prefs.putString("url", updateUrl);
  server.send(200, "text/html", page("Updating",
              "<p>Empyr is downloading the new version. Watch the board's screen; it restarts by itself. "
              "If it shows UPDATE FAILED, check the update address and try again.</p>"
              "<p><a href='/'>Back</a></p>"));
  pendingOnlineUpdate = true;
}

void runOnlineUpdate() {
  messageUntil = 0;
  gfx->fillRect(0, 0, 240, 7 * PX, BG);
  WiFiClientSecure client;
  client.setInsecure();
  httpUpdate.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  httpUpdate.rebootOnUpdate(true);
  httpUpdate.onProgress([](int done, int total) { drawProgress(done, total); });
  t_httpUpdate_return result = httpUpdate.update(client, updateUrl);
  if (result == HTTP_UPDATE_FAILED) {
    Serial.printf("Update failed: %s\n", httpUpdate.getLastErrorString().c_str());
    showMessage("UPDATE FAILED", 5000);
  } else if (result == HTTP_UPDATE_NO_UPDATES) {
    showMessage("NO UPDATE", 3000);
  }
}

void handleUploadChunk() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    messageUntil = 0;
    gfx->fillRect(0, 0, 240, 7 * PX, BG);
    uploadTotal = server.clientContentLength();
    Update.begin(UPDATE_SIZE_UNKNOWN);
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    Update.write(upload.buf, upload.currentSize);
    drawProgress(upload.totalSize, uploadTotal);
  } else if (upload.status == UPLOAD_FILE_END) {
    Update.end(true);
  }
}

void handleUploadDone() {
  bool ok = !Update.hasError();
  if (ok) {
    server.send(200, "text/html", page("Installed", "<p>Empyr is restarting with the new version.</p>"));
    delay(1000);
    ESP.restart();
  } else {
    server.send(200, "text/html", page("Install failed",
                "<p>That file didn't install. Check it's the empyr.bin file and try again.</p>"
                "<p><a href='/'>Back</a></p>"));
    showMessage("UPDATE FAILED", 5000);
  }
}

void startUpdateServer() {
  server.on("/", HTTP_GET, handleHome);
  server.on("/update-online", HTTP_POST, handleOnlineUpdate);
  server.on("/upload", HTTP_POST, handleUploadDone, handleUploadChunk);
  server.begin();
}

void startWifi() {
  prefs.begin("empyr", false);
  if (digitalRead(PIN_BTN_PLUS) == LOW) {  // held at start-up: forget the saved Wi-Fi
    prefs.remove("ssid");
    prefs.remove("pass");
    showMessage("WI-FI FORGOTTEN", 2000);
    delay(2000);
  }
  updateUrl = prefs.getString("url", "https://github.com/Entread/Empyr/releases/latest/download/empyr.bin");
  String ssid = prefs.getString("ssid", "");
  String pass = prefs.getString("pass", "");

  if (ssid.length() > 0) {
    showMessage("JOINING WI-FI", 20000);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname("empyr");
    WiFi.begin(ssid.c_str(), pass.c_str());
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) delay(200);

    wl_status_t status = WiFi.status();
    if (status == WL_NO_SSID_AVAIL) {
      lastWifiErrorShort = "NETWORK NOT FOUND";
      lastWifiError = "Empyr couldn't find the network \"" + ssid + "\". Check the name, and that it's a 2.4 GHz network.";
    } else if (status == WL_CONNECT_FAILED) {
      lastWifiErrorShort = "WRONG PASSWORD?";
      lastWifiError = "Empyr found \"" + ssid + "\" but couldn't join it. The password is probably wrong.";
    } else if (status != WL_CONNECTED) {
      lastWifiErrorShort = "COULDN'T JOIN";
      lastWifiError = "Empyr couldn't join \"" + ssid + "\" in time. Check the password, and that it's a 2.4 GHz network.";
    }
  }

  if (WiFi.status() == WL_CONNECTED) {
    MDNS.begin("empyr");
    MDNS.addService("http", "tcp", 80);
    startUpdateServer();
    String ip = "IP " + WiFi.localIP().toString();
    showMessage(ip.c_str(), 15000);
    Serial.printf("On Wi-Fi. Open http://empyr.local or http://%s\n", WiFi.localIP().toString().c_str());
  } else {
    startSetupPortal();
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_BAT_HOLD, OUTPUT);
  digitalWrite(PIN_BAT_HOLD, HIGH);

  for (auto &b : buttons) pinMode(b.pin, INPUT_PULLUP);

  // Reset the touch chip, then start I2C.
  pinMode(PIN_TP_RST, OUTPUT);
  digitalWrite(PIN_TP_RST, LOW);
  delay(10);
  digitalWrite(PIN_TP_RST, HIGH);
  delay(50);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);

  if (!gfx->begin()) Serial.println("Screen did not start");
  pinMode(PIN_LCD_BL, OUTPUT);
  digitalWrite(PIN_LCD_BL, HIGH);

  newGame();
  drawEverything();
  Serial.printf("Empyr %s\n", EMPYR_VERSION);
  startWifi();
  lastTick = millis();
}

// Which plot is under a touch point, or -1. A tap in the gap counts
// for the plot to its left or above, so every spot on the grid hits a plot.
int plotAt(int tx, int ty) {
  if (tx < GRID_X * PX || ty < GRID_Y * PX) return -1;
  int col = (tx - GRID_X * PX) / (PITCH * PX);
  int row = (ty - GRID_Y * PX) / (PITCH * PX);
  if (col >= GRID_N) col = GRID_N - 1;
  if (row >= GRID_N) row = GRID_N - 1;
  return row * GRID_N + col;
}

void loop() {
  if (setupMode) dns.processNextRequest();
  server.handleClient();
  if (pendingOnlineUpdate) {
    pendingOnlineUpdate = false;
    runOnlineUpdate();
  }

  int tx = 0, ty = 0;
  bool touching = readTouch(tx, ty);
  bool newTouch = touching && !wasTouching;
  wasTouching = touching;
  bool left = pressed(buttons[0]);
  bool middle = pressed(buttons[1]);
  bool right = pressed(buttons[2]);

  // While the Wi-Fi setup instructions are showing, any button or tap
  // goes back to the game. The setup network stays up in the background.
  if (setupScreen) {
    if (left || middle || right || newTouch) {
      setupScreen = false;
      drawEverything();
      lastTick = millis();
    }
    delay(10);
    return;
  }

  if (menuOpen) {
    if (left) { menuIndex = (menuIndex + menuCount - 1) % menuCount; drawMenu(); }
    if (right) { menuIndex = (menuIndex + 1) % menuCount; drawMenu(); }
    if (middle) confirmMenu();
    if (newTouch) {
      int rowTop = MENU_Y + 24;
      if (tx >= MENU_X && tx < MENU_X + MENU_W && ty >= rowTop && ty < rowTop + menuCount * MENU_ROW) {
        menuIndex = (ty - rowTop) / MENU_ROW;
        confirmMenu();
      } else {
        closeMenu();
      }
    }
  } else {
    if (left) selectPlot((selected + CELLS - 1) % CELLS);
    if (right) selectPlot((selected + 1) % CELLS);
    if (middle) openMenuOrInfo();
    if (newTouch) {
      int index = plotAt(tx, ty);
      if (index == selected) {
        openMenuOrInfo();
      } else if (index >= 0) {
        selectPlot(index);
        Plot &p = plots[index];
        showMessage(p.building == B_NONE ? TERRAIN_NAMES[p.terrain] : BUILDING_NAMES[p.building]);
      }
    }
  }

  if (millis() - lastTick >= TICK_MS) {
    lastTick += TICK_MS;
    gameTick();
  }

  if (messageUntil && millis() > messageUntil) {
    messageUntil = 0;
    drawStatusBar();
  }

  delay(10);
}
