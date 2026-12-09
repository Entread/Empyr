/*
  Empyr - Step 2: One town, plus saving and the story crawl
  ---------------------------------------------------------
  One tile, one town. The game is saved to flash, and time keeps passing
  while the board is off (see "Coming back" below).

  How to play
  - Left / right buttons (or a tap) select a plot.
  - Middle button, or tapping the selected plot again, opens the build
    menu on an empty plot, or shows what a building is doing.
  - Time passes on its own: one tick per second.
  - Farms make food, lumber camps make materials, libraries make
    knowledge. Each needs one worker. People eat food; with spare food
    the town grows, up to its housing limit. Houses raise that limit.
  - A "z" in a building's corner means it has no worker.
  - Swipe down from the top of the screen to read the chronicle.

  Coming back
  - The game saves itself every minute and after each build.
  - When the board starts again, it reads the time from the internet
    (needs Wi-Fi) and plays the time it was off at Idle speed: one tick a
    minute, up to 24 hours. Without Wi-Fi no time passes.
  - Then a story crawl tells what happened: good news in gold, bad news in
    red. Tap to pause, drag up or down (or L / R) to scroll, M to play.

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
#include "crawl_font.h"

#define EMPYR_VERSION "0.9.1"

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
const uint16_t GOOD_INK = 0x7E91; // #7fd18b, green: good news
const uint16_t BAD_INK  = 0xFE87; // #ffd23f, yellow: problems and bad news
const uint16_t GOLD_INK = 0xF5C7; // #f0b93a, the score and the crawl's pause sign
const uint16_t DIM_INK  = 0x8C2F; // #8a867a, gray
const uint16_t FRAME_INK = 0x3185; // #34322c, dark frames in the world view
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
enum Building { B_NONE, B_TOWN, B_HOUSE, B_FARM, B_LUMBER, B_LIBRARY, B_MINE, B_WORKSHOP, B_UNIVERSITY };

const char *TERRAIN_NAMES[] = {"GRASSLAND", "RIVER", "FOREST", "HILLS", "MOUNTAIN"};
const char *BUILDING_NAMES[] = {"", "TOWN CENTER", "HOUSE", "FARM", "LUMBER CAMP", "LIBRARY", "MINE", "WORKSHOP", "UNIVERSITY"};
const char *BUILDING_SHORT[] = {"", "TOWN", "HOUSE", "FARM", "CAMP", "LIBRARY", "MINE", "WORKSHOP", "UNIVERSITY"};
const int BUILD_COST[] = {0, 0, 15, 10, 8, 25, 15, 30, 45};    // materials
const int BUILD_TICKS[] = {0, 0, 12, 8, 8, 16, 10, 14, 20};    // ticks with a worker on it
const int AGE_UNLOCK[] = {0, 0, 0, 0, 0, 0, 1, 2, 3};          // the age each building needs

// Ages: Stone, Bronze, Iron, Medieval.
const char *AGE_NAMES[] = {"STONE", "BRONZE", "IRON", "MEDIEVAL"};
const int AGE_COST[] = {0, 50, 120, 220};  // knowledge to start each age
const int AGE_TICKS = 20;                  // ticks an age change takes
const int AGE_BONUS = 25;                  // % more output per age
const int ROOM_PER_AGE = 1;                // extra room per house per age
const int WORKSHOP_BOOST = 50;             // % faster building per working workshop

// Pace. A game is 1,440 ticks.
const uint32_t GAME_LENGTH = 1440;
const char *SPEED_NAMES[] = {"IDLE", "WATCHING", "ENGAGED"};
const unsigned long SPEED_MS[] = {60000, 6000, 500};  // one tick every...
const unsigned long SLOW_AFTER_MS = 2 * 60000UL;      // no input this long: Engaged slows to Watching
const unsigned long IDLE_AFTER_MS = 10 * 60000UL;     // then this much longer: Idle, screen dims

const long FOOD_PER_FARM = 50;        // on grassland
const long FOOD_PER_RIVER_FARM = 80;
const long MATERIALS_PER_CAMP = 20;
const long MATERIALS_PER_MINE = 30;
const long KNOWLEDGE_PER_LIBRARY = 20;
const long KNOWLEDGE_PER_UNIVERSITY = 50;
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
  uint16_t progress;  // construction done, in hundredths of a tick
  bool built;
  bool worked;        // has a worker this tick
};

Plot plots[CELLS];
long food, materials, knowledge;  // hundredths
int people;
int growCounter = 0, starveCounter = 0;
unsigned long lastTick = 0;
unsigned long tickCount = 0;
bool foodOut = false;         // the food stores are empty (told once)
bool fullWarned = false;      // "town is full" told once until there's room again
uint16_t knowMilestone = 0;   // knowledge milestones reached (every 25)
bool quiet = false;           // true while catching up on time away: no drawing
uint8_t age = 0;              // 0 Stone, 1 Bronze, 2 Iron, 3 Medieval
uint8_t advancingTo = 0;      // the age being started, or 0
uint16_t ageProgress = 0;
bool gameOver = false, newBest = false;
uint8_t speedChoice = 2;      // the speed the player picked
uint8_t curSpeed = 2;         // the speed now, after slowing down on its own
bool dimmed = false;
bool screenOff = false;

// ---------- The world: 3 x 3 maps, home in the middle ----------
// The wild maps are made from a seed, so only the seed is saved.
const int HOME_MAP = 4;
enum Theme { TH_HOME, TH_MOUNTAIN, TH_HILLS, TH_FOREST, TH_RIVER };
const char *MAP_NAMES[9] = {"HIGH PEAKS", "NORTH HILLS", "DEEP FOREST", "WEST WOODS", "HOME", "EAST HILLS", "RIVER DELTA", "SOUTH MARSH", "IRON PEAKS"};
const uint8_t MAP_THEME[9] = {TH_MOUNTAIN, TH_HILLS, TH_FOREST, TH_FOREST, TH_HOME, TH_HILLS, TH_RIVER, TH_RIVER, TH_MOUNTAIN};
uint32_t worldSeed = 1;
uint8_t view = HOME_MAP;            // the map on screen
uint8_t wildTerrain[9][CELLS];
bool worldOpen = false, worldHold = false;  // the world view, and whether holding M opened it
int worldSel = HOME_MAP;      // backlight off from the town center; the game keeps running
unsigned long lastInput = 0;

const uint32_t MAX_CATCHUP = 1440;  // ticks played for time away (24 h at 1 a minute)

// ---------- Chronicle ----------
// Everything worth telling the player is an event. The last 40 are kept
// in a ring and saved with the game.
enum EventKind { EV_NEWGAME, EV_AWAY, EV_BUILT, EV_GREW, EV_STARVED, EV_FOOD_OUT, EV_FULL, EV_KNOWLEDGE, EV_END, EV_AGE, EV_SOLD };
struct Event {
  uint32_t tick;
  uint8_t kind;
  uint8_t a;    // building kind for EV_BUILT
  uint16_t b;   // a number: people, minutes away, knowledge
};
const int MAX_EVENTS = 40;
Event events[MAX_EVENTS];
uint32_t eventCount = 0;  // events ever; the newest is events[(eventCount - 1) % MAX_EVENTS]

// What changed while the board was off, for the crawl.
struct Report {
  bool clock;           // false: no internet time, so no time passed
  uint32_t minutes;
  long food0, materials0, knowledge0;
  int people0;
  uint32_t firstEvent;  // eventCount when the time away began
};
Report report;

// The saved game.
const uint32_t SAVE_MAGIC = 0x454D5031;  // "EMP1"
const uint16_t SAVE_VERSION = 3;
struct SaveData {
  uint32_t magic;
  uint16_t version, cells;
  uint32_t savedAt;     // internet time of the save, or 0 if unknown
  uint32_t tick;
  int32_t food, materials, knowledge;
  int16_t people, growCounter, starveCounter;
  uint8_t foodOut, fullWarned;
  uint16_t knowMilestone;
  uint8_t age, advancingTo, gameOver, speedChoice;
  uint16_t ageProgress;
  uint32_t eventCount;
  Plot plots[CELLS];
  Event events[MAX_EVENTS];
  uint32_t worldSeed;  // added in 0.9.0
  uint8_t view;
};
SaveData saveData;
uint32_t loadedSavedAt = 0;
void saveGame();  // further down, after the Wi-Fi settings store
void saveBest();
uint32_t bestScore = 0;

// ---------- Screen state ----------
int selected = TOWN_PLOT;         // plot index (row * GRID_N + col)
unsigned long messageUntil = 0;   // when a status-bar message expires
bool crawlOpen = false;           // the story crawl fills the screen

// Menus: a title and up to 8 rows. Each row is an action and its argument.
enum MenuAction { ACT_CANCEL, ACT_BUILD, ACT_AGE, ACT_NEWGAME, ACT_YES_NEWGAME, ACT_SELL, ACT_SCREEN_OFF };
struct MenuItem {
  uint8_t act;
  uint8_t arg;  // building kind, age, or 1 for a "NO" cancel
};
bool menuOpen = false;
const char *menuTitle = "";
MenuItem menuItems[8];
int menuCount = 0;
int menuIndex = 0;
const int MENU_X = 12, MENU_W = 216, MENU_ROW = 24;

// End-of-game score, part by part. (Up here so Arduino knows the type early.)
struct Score {
  int people, buildings, buildingPts, knowledge, stores, storePts, total;
};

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
  if (quiet || crawlOpen || gameOver || worldOpen) return;
  gfx->fillRect(0, 0, 240, 7 * PX, BG);
  if (view != HOME_MAP) {  // on a wild map: its name
    gfx->setTextSize(2);
    gfx->setTextColor(INK);
    gfx->setCursor(12, 3);
    gfx->print(MAP_NAMES[view]);
    blit(I_SPEED[curSpeed], 5, 73, 1, curSpeed < speedChoice ? DIM_INK : INK);
    return;
  }
  blit(I_FOOD, 5, 2, 1);       drawNumber(food / 100, 8, 1);
  blit(I_MATERIALS, 5, 21, 1); drawNumber(materials / 100, 27, 1);
  blit(I_KNOWLEDGE, 5, 40, 1); drawNumber(knowledge / 100, 46, 1);
  blit(I_PEOPLE, 5, 59, 1);    drawNumber(people, 65, 1);
  // Speed: gray while the game has slowed itself down. Tap it to change.
  blit(I_SPEED[curSpeed], 5, 73, 1, curSpeed < speedChoice ? DIM_INK : INK);
}

void showMessage(const char *text, unsigned long ms = 1500, uint16_t color = INK) {
  if (quiet || crawlOpen || gameOver || worldOpen) return;
  gfx->fillRect(0, 0, 240, 7 * PX, BG);
  gfx->setTextSize(2);
  gfx->setTextColor(color);
  gfx->setCursor(12, 3);
  gfx->print(text);
  messageUntil = millis() + ms;
}

const char *const *buildingSprite(int kind) {
  switch (kind) {
    case B_TOWN: return S_TOWN_AGE[age];
    case B_HOUSE: return S_HOUSE_AGE[age];
    case B_MINE: return S_MINE;
    case B_WORKSHOP: return S_WORKSHOP;
    case B_UNIVERSITY: return S_UNIVERSITY;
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
  return kind == B_FARM || kind == B_LUMBER || kind == B_LIBRARY || kind == B_MINE || kind == B_WORKSHOP || kind == B_UNIVERSITY;
}

void drawPlot(int index) {
  if (menuOpen || quiet || crawlOpen || gameOver || worldOpen) return;  // something covers the map
  Plot &p = plots[index];
  int ox = GRID_X + (index % GRID_N) * PITCH;
  int oy = GRID_Y + (index / GRID_N) * PITCH;
  if (view != HOME_MAP) {  // a wild map: terrain only, for now
    gfx->fillRect(ox * PX, oy * PX, PLOT * PX, PLOT * PX, BG);
    blit(terrainSprite(wildTerrain[view][index]), 12, ox, oy);
    if (index == selected) blit(S_BRACKET, 12, ox, oy, SEL);
    return;
  }
  gfx->fillRect(ox * PX, oy * PX, PLOT * PX, PLOT * PX, BG);
  if (p.building == B_NONE) {
    blit(terrainSprite(p.terrain), 12, ox, oy);
  } else if (!p.built) {
    blit(S_SCAFFOLD, 12, ox, oy);
    int done = p.progress / 10 / BUILD_TICKS[p.building];  // 0..10 art pixels
    if (done > 10) done = 10;
    gfx->fillRect((ox + 1) * PX, (oy + 11) * PX, done * PX, PX, INK);
  } else {
    blit(buildingSprite(p.building), 12, ox, oy);
    if (needsWorker(p.building) && !p.worked) blit(S_IDLE, 12, ox, oy);
    if (p.building == B_TOWN && advancingTo) {  // green bar while the age changes
      gfx->fillRect((ox + 1) * PX, (oy + 11) * PX, ageProgress * 10 / AGE_TICKS * PX, PX, GOOD_INK);
    }
  }
  if (index == selected) blit(S_BRACKET, 12, ox, oy, SEL);
}

void selectPlot(int index) {
  int old = selected;
  selected = index;
  drawPlot(old);
  drawPlot(selected);
}

// Text in the board's built-in font, centred. Size 2 letters are 12 pixels apart.
void centerText(const char *text, int y, uint16_t color, int size = 2) {
  gfx->setTextSize(size);
  gfx->setTextColor(color);
  gfx->setCursor((240 - (int)strlen(text) * 6 * size + size) / 2, y);
  gfx->print(text);
}

// ---------- Score ----------
Score score() {
  Score s;
  s.buildings = 0;
  for (auto &p : plots) {
    if (p.built && p.building != B_NONE && p.building != B_TOWN) s.buildings++;
  }
  s.people = people * 10;
  s.buildingPts = s.buildings * 5;
  s.knowledge = knowledge / 100;
  s.stores = food / 100 + materials / 100;
  s.storePts = s.stores / 10;
  s.total = s.people + s.buildingPts + s.knowledge + s.storePts;
  return s;
}

void drawEnd() {
  gfx->fillScreen(BG);
  Score s = score();
  char text[24];
  centerText("THE DAY IS DONE", 12, INK);
  centerText("SCORE", 40, DIM_INK);
  snprintf(text, sizeof(text), "%d", s.total);
  centerText(text, 60, GOLD_INK, 4);
  gfx->setTextSize(2);
  gfx->setTextColor(INK);
  char label[16];
  int rowsVal[4] = {s.people, s.buildingPts, s.knowledge, s.storePts};
  for (int i = 0; i < 4; i++) {
    if (i == 0) snprintf(label, sizeof(label), "PEOPLE %d", people);
    if (i == 1) snprintf(label, sizeof(label), "BUILDINGS %d", s.buildings);
    if (i == 2) snprintf(label, sizeof(label), "KNOWLEDGE %d", s.knowledge);
    if (i == 3) snprintf(label, sizeof(label), "STORES %d", s.stores);
    snprintf(text, sizeof(text), "%-14s%4d", label, rowsVal[i]);
    gfx->setCursor(12, 104 + i * 20);
    gfx->print(text);
  }
  if (newBest) {
    centerText("NEW BEST!", 190, GOOD_INK);
  } else {
    snprintf(text, sizeof(text), "BEST %lu", (unsigned long)bestScore);
    centerText(text, 190, DIM_INK);
  }
  centerText("M: NEW GAME", 214, INK);
}

// ---------- World ----------
void makeWorld() {
  uint32_t r = worldSeed;
  for (int m = 0; m < 9; m++) {
    for (int k = 0; k < CELLS; k++) {
      r = r * 1103515245 + 12345;
      float x = (r >> 8) / 16777216.0f;
      uint8_t t = T_GRASS;
      switch (MAP_THEME[m]) {
        case TH_FOREST: t = x < .6f ? T_FOREST : x < .9f ? T_GRASS : T_HILLS; break;
        case TH_HILLS: t = x < .5f ? T_HILLS : x < .8f ? T_GRASS : T_MOUNTAIN; break;
        case TH_MOUNTAIN: t = x < .5f ? T_MOUNTAIN : x < .8f ? T_HILLS : T_GRASS; break;
        case TH_RIVER: t = (k % GRID_N == 2 || (k / GRID_N == 2 && x < .5f)) ? T_RIVER : x < .75f ? T_GRASS : T_FOREST; break;
      }
      wildTerrain[m][k] = t;
    }
  }
}

// A sprite at 1 screen pixel per art pixel, for the world view.
void miniBlit(const char *const rows[], int sx, int sy, uint16_t color) {
  for (int y = 0; y < 12; y++) {
    const char *row = rows[y];
    int x = 0;
    while (x < 12) {
      if (row[x] == '#') {
        int w = 0;
        while (x + w < 12 && row[x + w] == '#') w++;
        gfx->fillRect(sx + x, sy + y, w, 1, color);
        x += w;
      } else {
        x++;
      }
    }
  }
}

void drawWorld() {
  gfx->fillScreen(BG);
  gfx->setTextSize(2);
  gfx->setTextColor(INK);
  gfx->setCursor(12, 3);
  gfx->print(MAP_NAMES[worldSel]);
  for (int m = 0; m < 9; m++) {
    int x = 6 + (m % 3) * 78, y = 24 + (m / 3) * 72;
    for (int k = 0; k < CELLS; k++) {
      int sx = x + 6 + (k % GRID_N) * 12, sy = y + 4 + (k / GRID_N) * 12;
      if (m == HOME_MAP) {
        Plot &p = plots[k];
        miniBlit(p.building == B_NONE ? terrainSprite(p.terrain) : !p.built ? S_SCAFFOLD : buildingSprite(p.building), sx, sy, INK);
      } else {
        miniBlit(terrainSprite(wildTerrain[m][k]), sx, sy, DIM_INK);
      }
    }
    uint16_t frame = m == worldSel ? SEL : m == view ? INK : FRAME_INK;
    gfx->drawRect(x + 1, y + 1, 70, 66, frame);
    if (m == worldSel) gfx->drawRect(x + 2, y + 2, 68, 64, frame);
  }
}

void drawEverything() {
  if (gameOver) {
    drawEnd();
    return;
  }
  if (worldOpen) {
    drawWorld();
    return;
  }
  gfx->fillScreen(BG);
  drawStatusBar();
  for (int x = 4; x < 76; x += 2) gfx->fillRect(x * PX, 7 * PX, PX, PX, INK);  // dotted line
  for (int i = 0; i < CELLS; i++) drawPlot(i);
}

// ---------- Events ----------
// Good news is green, problems and bad news are yellow, the rest is plain ink.
int eventMood(int kind) {
  if (kind == EV_BUILT || kind == EV_GREW || kind == EV_KNOWLEDGE || kind == EV_END || kind == EV_AGE) return 1;
  if (kind == EV_STARVED || kind == EV_FOOD_OUT || kind == EV_FULL) return -1;
  return 0;
}

uint16_t moodColor(int mood) {
  return mood > 0 ? GOOD_INK : mood < 0 ? BAD_INK : INK;
}

// "3 HOURS 12 MINUTES"
void durationText(uint32_t minutes, char *out, int size) {
  uint32_t d = minutes / 1440, h = minutes / 60 % 24, m = minutes % 60;
  if (d > 0) snprintf(out, size, "%lu DAY%s %lu HOUR%s", (unsigned long)d, d == 1 ? "" : "S", (unsigned long)h, h == 1 ? "" : "S");
  else if (h > 0 && m == 0) snprintf(out, size, "%lu HOUR%s", (unsigned long)h, h == 1 ? "" : "S");
  else if (h > 0) snprintf(out, size, "%lu HOUR%s %lu MINUTE%s", (unsigned long)h, h == 1 ? "" : "S", (unsigned long)m, m == 1 ? "" : "S");
  else snprintf(out, size, "%lu MINUTE%s", (unsigned long)m, m == 1 ? "" : "S");
}

// The sentence for the crawl.
void eventText(const Event &e, char *out, int size) {
  char d[40];
  switch (e.kind) {
    case EV_NEWGAME: snprintf(out, size, "A NEW TOWN WAS FOUNDED BY THE RIVER."); break;
    case EV_AWAY: durationText(e.b, d, sizeof(d)); snprintf(out, size, "YOU WERE AWAY FOR %s.", d); break;
    case EV_BUILT: snprintf(out, size, "A %s WAS FINISHED.", BUILDING_NAMES[e.a]); break;
    case EV_GREW: snprintf(out, size, "THE TOWN GREW TO %u PEOPLE.", e.b); break;
    case EV_STARVED: snprintf(out, size, "HUNGER TOOK A LIFE. %u PEOPLE REMAIN.", e.b); break;
    case EV_FOOD_OUT: snprintf(out, size, "THE FOOD STORES RAN EMPTY."); break;
    case EV_FULL: snprintf(out, size, "THE TOWN IS FULL AT %u PEOPLE. IT NEEDS MORE HOUSES.", e.b); break;
    case EV_KNOWLEDGE: snprintf(out, size, "THE SCHOLARS REACHED %u KNOWLEDGE.", e.b); break;
    case EV_END: snprintf(out, size, "THE DAY ENDED WITH A SCORE OF %u.", e.b); break;
    case EV_AGE: snprintf(out, size, "THE %s AGE BEGAN.", AGE_NAMES[e.b & 3]); break;
    case EV_SOLD: snprintf(out, size, "A %s WAS TORN DOWN FOR %u MATERIALS.", BUILDING_NAMES[e.a], e.b); break;
    default: out[0] = 0;
  }
}

// The short version for the status bar ("" = say nothing).
void eventShort(const Event &e, char *out, int size) {
  switch (e.kind) {
    case EV_BUILT: snprintf(out, size, "%s BUILT", BUILDING_SHORT[e.a]); break;
    case EV_GREW: snprintf(out, size, "+1 PERSON"); break;
    case EV_STARVED: snprintf(out, size, "STARVING! -1"); break;
    case EV_FOOD_OUT: snprintf(out, size, "OUT OF FOOD!"); break;
    case EV_FULL: snprintf(out, size, "TOWN IS FULL"); break;
    case EV_KNOWLEDGE: snprintf(out, size, "KNOWLEDGE %u", e.b); break;
    case EV_END: snprintf(out, size, "GAME OVER"); break;
    case EV_AGE: snprintf(out, size, "%s AGE!", AGE_NAMES[e.b & 3]); break;
    default: out[0] = 0;
  }
}

void addEvent(int kind, int a = 0, int b = 0) {
  Event &e = events[eventCount % MAX_EVENTS];
  e.tick = tickCount;
  e.kind = kind;
  e.a = a;
  e.b = b > 65535 ? 65535 : b;
  eventCount++;
  char text[24];
  eventShort(e, text, sizeof(text));
  if (text[0]) showMessage(text, kind == EV_STARVED ? 2500 : 1800, moodColor(eventMood(kind)));
}

// ---------- Game ----------
void newGame() {
  for (int i = 0; i < CELLS; i++) {
    plots[i] = {START_TERRAIN[i / GRID_N][i % GRID_N], B_NONE, 0, false, false};
  }
  plots[TOWN_PLOT].building = B_TOWN;
  plots[TOWN_PLOT].built = true;
  food = 2000;
  materials = 2000;
  knowledge = 0;
  people = 3;
  growCounter = starveCounter = 0;
  tickCount = 0;
  foodOut = fullWarned = false;
  knowMilestone = 0;
  age = advancingTo = 0;
  ageProgress = 0;
  gameOver = newBest = false;
  selected = TOWN_PLOT;
  view = HOME_MAP;
  worldOpen = false;
  worldSeed = esp_random();
  makeWorld();
  eventCount = 0;
  addEvent(EV_NEWGAME);
}

void startOver() {
  menuOpen = false;
  newGame();
  saveGame();
  drawEverything();
  showMessage("NEW GAME");
}

void endGame() {
  gameOver = true;
  menuOpen = false;
  int total = score().total;
  newBest = total > (int)bestScore;
  if (newBest) {
    bestScore = total;
    saveBest();
  }
  addEvent(EV_END, 0, total);
  saveGame();
  if (!quiet && !crawlOpen) drawEverything();
}

int roomPerHouse() {
  return HOUSING_PER_HOUSE + age * ROOM_PER_AGE;
}

// Output with the age bonus.
long withAge(long amount) {
  return amount * (100 + age * AGE_BONUS) / 100;
}

int housing() {
  int houses = 0;
  for (auto &p : plots) {
    if (p.building == B_HOUSE && p.built) houses++;
  }
  return BASE_HOUSING + houses * roomPerHouse();
}

// Hands out workers: farms first, then building sites and workshops, then
// camps and mines, then libraries and universities. Returns how many people are idle.
int assignWorkers() {
  int free = people;
  for (auto &p : plots) p.worked = false;
  // Order of who gets a worker first.
  for (int pass = 0; pass < 4; pass++) {
    for (auto &p : plots) {
      if (free == 0) return 0;
      bool wants = false;
      if (pass == 0) wants = p.built && p.building == B_FARM;
      if (pass == 1) wants = (p.building != B_NONE && !p.built) || (p.built && p.building == B_WORKSHOP);
      if (pass == 2) wants = p.built && (p.building == B_LUMBER || p.building == B_MINE);
      if (pass == 3) wants = p.built && (p.building == B_LIBRARY || p.building == B_UNIVERSITY);
      if (wants) {
        p.worked = true;
        free--;
      }
    }
  }
  return free;
}

void openCrawl(int kind);  // further down

void gameTick() {
  if (gameOver) return;
  tickCount++;
  bool wasWorked[CELLS];
  for (int i = 0; i < CELLS; i++) wasWorked[i] = plots[i].worked;
  assignWorkers();

  food += TOWN_FOOD;
  materials += TOWN_MATERIALS;
  knowledge += TOWN_KNOWLEDGE;

  int workshops = 0;
  for (auto &p : plots) {
    if (p.built && p.worked && p.building == B_WORKSHOP) workshops++;
  }
  bool newAge = false;
  if (advancingTo) {
    if (++ageProgress >= AGE_TICKS) {
      age = advancingTo;
      advancingTo = 0;
      ageProgress = 0;
      addEvent(EV_AGE, 0, age);
      newAge = true;
      drawEverything();  // new art for the town center and houses
    } else {
      drawPlot(TOWN_PLOT);
    }
  }

  for (int i = 0; i < CELLS; i++) {
    Plot &p = plots[i];
    if (!p.worked) continue;
    if (!p.built) {
      p.progress += 100 + workshops * WORKSHOP_BOOST;
      if (p.progress >= BUILD_TICKS[p.building] * 100) {
        p.built = true;
        addEvent(EV_BUILT, p.building);
      }
      drawPlot(i);
      continue;
    }
    if (p.building == B_FARM) food += withAge(p.terrain == T_RIVER ? FOOD_PER_RIVER_FARM : FOOD_PER_FARM);
    if (p.building == B_LUMBER) materials += withAge(MATERIALS_PER_CAMP);
    if (p.building == B_MINE) materials += withAge(MATERIALS_PER_MINE);
    if (p.building == B_LIBRARY) knowledge += withAge(KNOWLEDGE_PER_LIBRARY);
    if (p.building == B_UNIVERSITY) knowledge += withAge(KNOWLEDGE_PER_UNIVERSITY);
  }
  for (int i = 0; i < CELLS; i++) {
    if (plots[i].worked != wasWorked[i]) drawPlot(i);
  }

  food -= people * FOOD_EATEN_PER_PERSON;

  if (food <= 0) {
    food = 0;
    growCounter = 0;
    if (!foodOut) {
      foodOut = true;
      addEvent(EV_FOOD_OUT);
    }
    if (++starveCounter >= TICKS_TO_STARVE && people > 1) {
      people--;
      starveCounter = 0;
      addEvent(EV_STARVED, 0, people);
    }
  } else {
    if (food >= 500) foodOut = false;  // 5 food back in store before "ran out" can be told again
    starveCounter = 0;
    int room = housing();
    if (people < room) fullWarned = false;
    if (food >= FOOD_TO_GROW && people < room) {
      if (++growCounter >= TICKS_TO_GROW) {
        people++;
        food -= FOOD_COST_OF_PERSON;
        growCounter = 0;
        addEvent(EV_GREW, 0, people);
      }
    } else {
      growCounter = 0;
      if (food >= FOOD_TO_GROW && !fullWarned) {
        fullWarned = true;
        addEvent(EV_FULL, 0, room);
      }
    }
  }

  if (knowledge / 100 / 25 > knowMilestone) {
    knowMilestone = knowledge / 100 / 25;
    addEvent(EV_KNOWLEDGE, 0, knowMilestone * 25);
  }

  if (!messageUntil) drawStatusBar();
  if (tickCount >= GAME_LENGTH) endGame();
  else if (!quiet && tickCount % 60 == 0) saveGame();
  if (newAge && !quiet) openCrawl(10 + age);  // the new age's story
}

// ---------- Menus ----------
bool canBuildOn(int kind, int terrain) {
  if (age < AGE_UNLOCK[kind]) return false;
  if (kind == B_FARM) return terrain == T_GRASS || terrain == T_RIVER;
  if (kind == B_LUMBER) return terrain == T_FOREST;
  if (kind == B_MINE) return terrain == T_HILLS;
  if (kind == B_HOUSE || kind == B_LIBRARY || kind == B_WORKSHOP || kind == B_UNIVERSITY) return terrain == T_GRASS;
  return false;
}

// The menu sits in the middle of the screen, a little higher when it's long.
int menuTop() {
  int top = (240 - (36 + menuCount * MENU_ROW)) / 2;
  return top < 80 ? top : 80;
}

// Selling gives back 90% of the cost, rounded.
int sellValue(int kind) {
  return (BUILD_COST[kind] * 9 + 5) / 10;
}

void menuLabel(const MenuItem &it, char *text, int size) {
  switch (it.act) {
    case ACT_BUILD: snprintf(text, size, "%-12s%4d", BUILDING_NAMES[it.arg], BUILD_COST[it.arg]); break;
    case ACT_AGE: {
      char name[16];
      snprintf(name, sizeof(name), "%s AGE", AGE_NAMES[it.arg]);
      snprintf(text, size, "%-12s%4d", name, AGE_COST[it.arg]);
      break;
    }
    case ACT_NEWGAME: snprintf(text, size, "NEW GAME"); break;
    case ACT_SCREEN_OFF: snprintf(text, size, "SCREEN OFF"); break;
    case ACT_SELL: {
      char value[8];
      snprintf(value, sizeof(value), "+%d", sellValue(it.arg));
      snprintf(text, size, "%-12s%4s", "SELL", value);
      break;
    }
    case ACT_YES_NEWGAME: snprintf(text, size, "YES, NEW GAME"); break;
    default: snprintf(text, size, it.arg ? "NO" : "CANCEL");
  }
}

void drawMenu() {
  int top = menuTop(), h = 36 + menuCount * MENU_ROW;
  gfx->fillRect(MENU_X - 4, top, MENU_W + 8, h, BG);
  gfx->drawRect(MENU_X - 4, top, MENU_W + 8, h, INK);
  gfx->drawRect(MENU_X - 2, top + 2, MENU_W + 4, h - 4, INK);
  gfx->setTextSize(2);
  gfx->setTextColor(INK);
  gfx->setCursor(MENU_X + 6, top + 8);
  gfx->print(menuTitle);
  for (int i = 0; i < menuCount; i++) {
    int y = top + 28 + i * MENU_ROW;
    bool on = (i == menuIndex);
    gfx->fillRect(MENU_X, y, MENU_W, MENU_ROW - 2, on ? INK : BG);
    gfx->setTextColor(on ? BG : INK);
    gfx->setCursor(MENU_X + 6, y + 3);
    char text[24];
    menuLabel(menuItems[i], text, sizeof(text));
    gfx->print(text);
  }
}

void showMenu(const char *title, int startIndex) {
  menuTitle = title;
  menuIndex = startIndex;
  menuOpen = true;
  drawMenu();
}

void closeMenu() {
  menuOpen = false;
  drawEverything();
}

void addMenuItem(int act, int arg = 0) {
  if (menuCount < 8) menuItems[menuCount++] = {(uint8_t)act, (uint8_t)arg};
}

void openMenuOrInfo() {
  if (view != HOME_MAP) {
    showMessage("WILDS: NOT YOURS", 1800, BAD_INK);
    return;
  }
  Plot &p = plots[selected];
  char text[24];
  if (p.building != B_NONE && p.building != B_TOWN) {
    // Any building but the town center: show its info, offer to sell it. CANCEL is picked first.
    uint16_t color = INK;
    if (!p.built) snprintf(text, sizeof(text), "BUILDING %d%%", p.progress / BUILD_TICKS[p.building]);
    else if (p.building == B_HOUSE) snprintf(text, sizeof(text), "HOUSE: ROOM +%d", roomPerHouse());
    else {
      snprintf(text, sizeof(text), "%s: %s", BUILDING_SHORT[p.building], p.worked ? "WORKING" : "NO WORKER");
      if (!p.worked) color = BAD_INK;
    }
    menuCount = 0;
    addMenuItem(ACT_SELL, p.building);
    addMenuItem(ACT_CANCEL);
    showMenu(BUILDING_NAMES[p.building], 1);
    showMessage(text, 2500, color);
    return;
  }
  if (p.building == B_TOWN) {
    // The town center: next age, new game, cancel.
    menuCount = 0;
    if (advancingTo) {
      snprintf(text, sizeof(text), "%s AGE %d%%", AGE_NAMES[advancingTo], ageProgress * 100 / AGE_TICKS);
    } else {
      snprintf(text, sizeof(text), "PEOPLE %d/%d", people, housing());
      if (age < 3) addMenuItem(ACT_AGE, age + 1);
    }
    addMenuItem(ACT_SCREEN_OFF);
    addMenuItem(ACT_NEWGAME);
    addMenuItem(ACT_CANCEL);
    showMenu("TOWN    KNOWLEDGE", 0);
    showMessage(text, 2500);
    return;
  }
  menuCount = 0;
  const int order[] = {B_FARM, B_LUMBER, B_MINE, B_HOUSE, B_LIBRARY, B_WORKSHOP, B_UNIVERSITY};
  for (int kind : order) {
    if (canBuildOn(kind, p.terrain)) addMenuItem(ACT_BUILD, kind);
  }
  if (menuCount == 0) {
    showMessage(p.terrain == T_HILLS ? "MINES NEED BRONZE" : "CAN'T BUILD HERE", 1500, BAD_INK);
    return;
  }
  addMenuItem(ACT_CANCEL);
  showMenu("BUILD   MATERIALS", 0);
}

void confirmMenu() {
  MenuItem it = menuItems[menuIndex];
  char text[24];
  if (it.act == ACT_NEWGAME) {  // ask first, with NO already picked
    menuCount = 0;
    addMenuItem(ACT_YES_NEWGAME);
    addMenuItem(ACT_CANCEL, 1);
    drawEverything();
    showMenu("START OVER?", 1);
    return;
  }
  if (it.act == ACT_YES_NEWGAME) {
    startOver();
    return;
  }
  if (it.act == ACT_SCREEN_OFF) {
    closeMenu();
    screenOff = true;
    analogWrite(PIN_LCD_BL, 0);
    return;
  }
  if (it.act == ACT_SELL) {
    Plot &p = plots[selected];
    int value = sellValue(p.building);
    materials += value * 100L;
    addEvent(EV_SOLD, p.building, value);
    p.building = B_NONE;
    p.built = false;
    p.worked = false;
    p.progress = 0;
    closeMenu();
    snprintf(text, sizeof(text), "SOLD +%d MATERIALS", value);
    showMessage(text, 2000, GOOD_INK);
    saveGame();
    return;
  }
  if (it.act == ACT_AGE) {
    int to = it.arg;
    closeMenu();
    if (knowledge < AGE_COST[to] * 100L) {
      snprintf(text, sizeof(text), "NEED %d KNOWLEDGE", AGE_COST[to]);
      showMessage(text, 2000, BAD_INK);
      return;
    }
    knowledge -= AGE_COST[to] * 100L;
    advancingTo = to;
    ageProgress = 0;
    drawPlot(TOWN_PLOT);
    snprintf(text, sizeof(text), "%s AGE...", AGE_NAMES[to]);
    showMessage(text);
    saveGame();
    return;
  }
  if (it.act != ACT_BUILD) {
    closeMenu();
    return;
  }
  int kind = it.arg;
  if (materials < BUILD_COST[kind] * 100L) {
    snprintf(text, sizeof(text), "NEED %d MATERIALS", BUILD_COST[kind]);
    closeMenu();
    showMessage(text, 2000, BAD_INK);
    return;
  }
  materials -= BUILD_COST[kind] * 100L;
  Plot &p = plots[selected];
  p.building = kind;
  p.built = false;
  p.progress = 0;
  closeMenu();
  showMessage("BUILDING...");
  saveGame();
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
  saveGame();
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
    saveGame();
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

// ---------- Saving ----------
bool clockKnown() {
  return time(nullptr) > 1700000000;  // after Nov 2023 means the internet time arrived
}

// Asks the internet for the time (needs Wi-Fi). Waits up to 6 seconds.
void syncClock() {
  if (WiFi.status() != WL_CONNECTED) return;
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  unsigned long start = millis();
  while (!clockKnown() && millis() - start < 6000) delay(100);
}

void saveGame() {
  SaveData &d = saveData;
  d.magic = SAVE_MAGIC;
  d.version = SAVE_VERSION;
  d.cells = CELLS;
  d.savedAt = clockKnown() ? (uint32_t)time(nullptr) : 0;
  d.tick = tickCount;
  d.food = food;
  d.materials = materials;
  d.knowledge = knowledge;
  d.people = people;
  d.growCounter = growCounter;
  d.starveCounter = starveCounter;
  d.foodOut = foodOut;
  d.fullWarned = fullWarned;
  d.knowMilestone = knowMilestone;
  d.age = age;
  d.advancingTo = advancingTo;
  d.gameOver = gameOver;
  d.speedChoice = speedChoice;
  d.ageProgress = ageProgress;
  d.eventCount = eventCount;
  memcpy(d.plots, plots, sizeof(plots));
  memcpy(d.events, events, sizeof(events));
  d.worldSeed = worldSeed;
  d.view = view;
  prefs.putBytes("game", &d, sizeof(d));
}

void saveBest() {
  prefs.putUInt("best", bestScore);
}

bool loadGame() {
  SaveData &d = saveData;
  // A 0.8 save (version 2) is the same without the world at the end: it gets a new world.
  size_t len = prefs.getBytesLength("game");
  size_t oldLen = offsetof(SaveData, worldSeed);
  if (len != sizeof(d) && len != oldLen) return false;
  prefs.getBytes("game", &d, len);
  if (d.magic != SAVE_MAGIC || d.cells != CELLS) return false;
  if (!(d.version == SAVE_VERSION && len == sizeof(d)) && !(d.version == 2 && len == oldLen)) return false;
  if (d.version == 2) {
    d.worldSeed = esp_random();
    d.view = HOME_MAP;
  }
  worldSeed = d.worldSeed;
  view = d.view < 9 ? d.view : HOME_MAP;
  makeWorld();
  loadedSavedAt = d.savedAt;
  tickCount = d.tick;
  food = d.food;
  materials = d.materials;
  knowledge = d.knowledge;
  people = d.people;
  growCounter = d.growCounter;
  starveCounter = d.starveCounter;
  foodOut = d.foodOut;
  fullWarned = d.fullWarned;
  knowMilestone = d.knowMilestone;
  age = d.age;
  advancingTo = d.advancingTo;
  gameOver = d.gameOver;
  speedChoice = curSpeed = d.speedChoice;
  ageProgress = d.ageProgress;
  eventCount = d.eventCount;
  memcpy(plots, d.plots, sizeof(plots));
  memcpy(events, d.events, sizeof(events));
  return true;
}

// Plays the time the board was off, without drawing, and notes what
// things were like before so the crawl can tell what changed.
void comeBack() {
  report.clock = clockKnown() && loadedSavedAt > 0;
  report.minutes = 0;
  report.food0 = food;
  report.materials0 = materials;
  report.knowledge0 = knowledge;
  report.people0 = people;
  report.firstEvent = eventCount;
  if (!report.clock) return;
  long secs = (long)time(nullptr) - (long)loadedSavedAt;
  if (secs < 0) secs = 0;
  report.minutes = secs / 60;
  uint32_t ticks = report.minutes < MAX_CATCHUP ? report.minutes : MAX_CATCHUP;
  quiet = true;
  addEvent(EV_AWAY, 0, report.minutes);
  for (uint32_t i = 0; i < ticks && !gameOver; i++) gameTick();
  quiet = false;
  saveGame();
}

// ---------- Story crawl ----------
// A Star Wars style crawl. The text is laid out as lines of 20 letters on a
// flat "tape", then drawn tilted away: 1.8 times the size at the bottom of the
// screen, smaller and fainter towards the top. Each frame is drawn into a
// picture in memory, then sent to the screen in one go.
const int CR_COLS = 20;             // letters per line
const int CR_LINE_H = 10;           // tape pixels per line: 7 for letters, 3 gap
const int CR_TAPE_W = CR_COLS * 6;  // 5 pixels a letter + 1 gap
const int CR_MAX_LINES = 240;
const float CR_SPEED = 11.0;        // tape pixels per second (about a line a second)
const float CR_HORIZON = -180;      // screen row where the text would shrink to nothing
enum CrColor { CR_BG, CR_INK, CR_GOOD, CR_BAD, CR_DIM };  // good is green, bad is yellow
const uint8_t CR_RGB[5][3] = {{14, 14, 12}, {233, 228, 212}, {127, 209, 139}, {255, 210, 63}, {138, 134, 122}};

char crText[CR_MAX_LINES][CR_COLS + 1];
uint8_t crColor[CR_MAX_LINES];
int crLines = 0;
bool crPaused = false, crDirty = false;
float crScroll = 0;
unsigned long crLastStep = 0, crLastDraw = 0;
uint16_t *frame = nullptr;
bool reportPending = false;  // show the report once the Wi-Fi setup screen is gone

uint16_t rgb565(int r, int g, int b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

void crAddLine(const char *text, int len, int color, bool center) {
  if (crLines >= CR_MAX_LINES) return;
  if (len > CR_COLS) len = CR_COLS;
  char *line = crText[crLines];
  memset(line, ' ', CR_COLS);
  line[CR_COLS] = 0;
  int at = center ? (CR_COLS - len) / 2 : 0;
  for (int i = 0; i < len; i++) line[at + i] = toupper(text[i]);
  crColor[crLines++] = color;
}

void crGap() {
  crAddLine("", 0, CR_INK, false);
}

// Adds a paragraph, wrapped at word breaks.
void crAdd(const char *text, int color, bool center = false) {
  int n = strlen(text), start = 0;
  while (start < n) {
    while (start < n && text[start] == ' ') start++;
    if (start >= n) break;
    int end = start + CR_COLS;
    if (end >= n) {
      end = n;
    } else {
      int cut = end;
      while (cut > start && text[cut] != ' ') cut--;
      if (cut > start) end = cut;
    }
    crAddLine(text + start, end - start, color, center);
    start = end;
  }
}

// "FOOD 20 TO 31", gold if it went up, red if it went down.
void crChange(const char *name, long before, long after) {
  char text[32];
  snprintf(text, sizeof(text), "%s %ld TO %ld", name, before, after);
  crAdd(text, after > before ? CR_GOOD : after < before ? CR_BAD : CR_INK);
}

int moodCr(int kind) {
  int mood = eventMood(kind);
  return mood > 0 ? CR_GOOD : mood < 0 ? CR_BAD : CR_INK;
}

void crFooter() {
  crGap();
  crGap();
  crAdd("TAP: PAUSE", CR_DIM, true);
  crAdd("DRAG, L, R: SCROLL", CR_DIM, true);
  crAdd("M: PLAY", CR_DIM, true);
}

// The crawl shown when the board starts again.
void buildReport() {
  char text[96], d[40];
  crLines = 0;
  crAdd("EMPYR", CR_INK, true);
  crGap();
  crAdd("WHILE YOU WERE AWAY", CR_INK, true);
  crGap();
  if (!report.clock) {
    crAdd("THERE WAS NO WI-FI CLOCK, SO NO TIME PASSED. YOUR TOWN WAITED FOR YOU.", CR_INK);
  } else {
    durationText(report.minutes, d, sizeof(d));
    snprintf(text, sizeof(text), "%s PASSED.", d);
    crAdd(text, CR_INK);
    if (report.minutes > MAX_CATCHUP) crAdd("ONLY THE FIRST DAY COUNTS.", CR_DIM);
  }
  crGap();
  crChange("FOOD", report.food0 / 100, food / 100);
  crChange("MATERIALS", report.materials0 / 100, materials / 100);
  crChange("KNOWLEDGE", report.knowledge0 / 100, knowledge / 100);
  crChange("PEOPLE", report.people0, people);
  crGap();
  uint32_t oldest = eventCount > MAX_EVENTS ? eventCount - MAX_EVENTS : 0;
  uint32_t from = report.firstEvent > oldest ? report.firstEvent : oldest;
  if (report.firstEvent < oldest) {
    crAdd("SO MUCH HAPPENED THAT THE OLDEST NEWS WAS LOST.", CR_DIM);
    crGap();
  }
  int told = 0;
  for (uint32_t i = from; i < eventCount; i++) {
    const Event &e = events[i % MAX_EVENTS];
    if (e.kind == EV_AWAY) continue;
    eventText(e, text, sizeof(text));
    crAdd(text, moodCr(e.kind));
    crGap();
    told++;
  }
  if (told == 0) crAdd("ALL WAS QUIET.", CR_INK);
  crFooter();
}

// The crawl you get by swiping down from the top: the last 40 events.
void buildChronicle() {
  char text[96];
  crLines = 0;
  crAdd("CHRONICLE", CR_INK, true);
  snprintf(text, sizeof(text), "TICK %lu", (unsigned long)tickCount);
  crAdd(text, CR_DIM, true);
  crGap();
  uint32_t oldest = eventCount > MAX_EVENTS ? eventCount - MAX_EVENTS : 0;
  for (uint32_t i = oldest; i < eventCount; i++) {
    const Event &e = events[i % MAX_EVENTS];
    snprintf(text, sizeof(text), "TICK %lu", (unsigned long)e.tick);
    crAdd(text, CR_DIM);
    eventText(e, text, sizeof(text));
    crAdd(text, moodCr(e.kind));
    crGap();
  }
  crFooter();
}

// The crawl that opens a new age.
const char *AGE_STORY[] = {"",
  "YOUR SMITHS HAVE LEARNED TO CAST BRONZE. STONE HALLS RISE WHERE HUTS ONCE STOOD.",
  "IRON TOOLS CHANGE EVERYTHING. TIMBER HALLS WITH STEEP ROOFS FILL THE TOWN.",
  "CASTLE WALLS AND GREAT HALLS. YOUR TOWN HAS BECOME A KINGDOM."};

void buildAgeCrawl(int a) {
  char text[96];
  crLines = 0;
  snprintf(text, sizeof(text), "THE %s AGE", AGE_NAMES[a]);
  crAdd(text, CR_INK, true);
  crGap();
  crAdd(AGE_STORY[a], CR_INK);
  crGap();
  for (int k = B_MINE; k <= B_UNIVERSITY; k++) {
    if (AGE_UNLOCK[k] != a) continue;
    snprintf(text, sizeof(text), "NEW: %s ON %s.", BUILDING_NAMES[k], k == B_MINE ? "HILLS" : "GRASSLAND");
    crAdd(text, CR_GOOD);
    crGap();
  }
  snprintf(text, sizeof(text), "FARMS, CAMPS, MINES AND SCHOLARS NOW MAKE %d%% MORE.", a * AGE_BONUS);
  crAdd(text, CR_GOOD);
  crGap();
  snprintf(text, sizeof(text), "EACH HOUSE NOW HOLDS %d PEOPLE.", roomPerHouse());
  crAdd(text, CR_GOOD);
  crFooter();
}

float crEnd() {
  return crLines * CR_LINE_H + 30;  // last line rests a little above the bottom
}

void drawCrawl() {
  const float dB = 239 - CR_HORIZON;  // bottom row's distance from the horizon
  const float D = dB / 1.8f;          // so the bottom row is drawn at 1.8x
  const uint16_t bg = BG;
  for (int y = 0; y < 240; y++) {
    uint16_t *row = frame + y * 240;
    for (int x = 0; x < 240; x++) row[x] = bg;
    float d = y - CR_HORIZON;
    float v = crScroll - D * (dB / d - 1);  // tape row seen on this screen row
    if (v < 0) continue;
    int vi = (int)v;
    int line = vi / CR_LINE_H, gy = vi % CR_LINE_H;
    if (line >= crLines || gy >= 7) continue;
    float fade = (y - 10) / 80.0f;  // fainter towards the top
    if (fade <= 0) continue;
    if (fade > 1) fade = 1;
    const uint8_t *c = CR_RGB[crColor[line]], *b = CR_RGB[CR_BG];
    uint16_t ink = rgb565(b[0] + (c[0] - b[0]) * fade, b[1] + (c[1] - b[1]) * fade, b[2] + (c[2] - b[2]) * fade);
    float step = D / d;  // tape pixels per screen pixel
    const char *txt = crText[line];
    for (int x = 0; x < 240; x++) {
      float u = CR_TAPE_W / 2.0f + (x - 119.5f) * step;
      if (u < 0 || u >= CR_TAPE_W) continue;
      int ui = (int)u, col = ui / 6, gx = ui % 6;
      char ch = txt[col];
      if (gx == 5 || ch <= ' ' || ch > '_') continue;
      if (FONT5X7[ch - 32][gy] & (0x10 >> gx)) row[x] = ink;
    }
  }
  // A few faint stars behind the text.
  uint32_t seed = 12345;
  uint16_t star = rgb565(90, 88, 80);
  for (int i = 0; i < 45; i++) {
    seed = seed * 1103515245 + 12345;
    int x = (seed >> 8) % 240;
    seed = seed * 1103515245 + 12345;
    int y = (seed >> 8) % 240;
    if (frame[y * 240 + x] == bg) frame[y * 240 + x] = star;
  }
  // Pause sign, top right.
  if (crPaused) {
    for (int y = 8; y < 20; y++) {
      for (int x = 222; x < 226; x++) frame[y * 240 + x] = GOLD_INK;
      for (int x = 229; x < 233; x++) frame[y * 240 + x] = GOLD_INK;
    }
  }
  gfx->draw16bitRGBBitmap(0, 0, frame, 240, 240);
}

// kind 0: what happened while away, 1: the chronicle, 10 + age: a new age.
void openCrawl(int kind) {
  if (!frame) frame = (uint16_t *)ps_malloc(240 * 240 * 2);
  if (!frame) frame = (uint16_t *)malloc(240 * 240 * 2);
  if (!frame) return;
  if (kind == 1) buildChronicle();
  else if (kind >= 10) buildAgeCrawl(kind - 10);
  else buildReport();
  menuOpen = false;
  messageUntil = 0;
  crawlOpen = true;
  crPaused = false;
  crScroll = 0;
  crDirty = true;
  crLastStep = millis();
}

void closeCrawl() {
  crawlOpen = false;
  drawEverything();
  lastTick = millis();  // the game waited while the crawl was open
}

void crawlScroll(float by) {
  crScroll += by;
  if (crScroll < 0) crScroll = 0;
  if (crScroll > crEnd()) crScroll = crEnd();
  crDirty = true;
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
  analogWrite(PIN_LCD_BL, 255);  // full brightness; dimmed when the game goes idle

  prefs.begin("empyr", false);
  bestScore = prefs.getUInt("best", 0);
  bool resumed = loadGame();
  if (!resumed) newGame();
  drawEverything();
  Serial.printf("Empyr %s\n", EMPYR_VERSION);
  startWifi();
  syncClock();
  if (resumed) {
    comeBack();
    if (setupScreen) reportPending = true;
    else openCrawl(0);
  }
  lastTick = lastInput = millis();
}

// Which plot is under a touch point, or -1 for the top row. A tap in the gap
// counts for the plot to its left or above, and a tap in the thin strip left
// of the grid (where the touch panel reads less well) counts for the first column.
int plotAt(int tx, int ty) {
  if (ty < GRID_Y * PX) return -1;
  if (tx < GRID_X * PX) tx = GRID_X * PX;
  int col = (tx - GRID_X * PX) / (PITCH * PX);
  int row = (ty - GRID_Y * PX) / (PITCH * PX);
  if (col >= GRID_N) col = GRID_N - 1;
  if (row >= GRID_N) row = GRID_N - 1;
  return row * GRID_N + col;
}

// Where the current touch started and last was.
int touchStartX = 0, touchStartY = 0, touchLastY = 0;
unsigned long touchStartMs = 0;
bool touchMoved = false, swipeDone = false, longDone = false, touchSwallowed = false;

void setBrightness(bool dim) {
  dimmed = dim;
  analogWrite(PIN_LCD_BL, screenOff ? 0 : dim ? 40 : 255);
}

// Any input: back to the chosen speed. Returns true if it only woke the screen.
bool wake() {
  lastInput = millis();
  bool was = dimmed || screenOff;
  screenOff = false;
  if (was) setBrightness(false);
  if (curSpeed != speedChoice) {
    curSpeed = speedChoice;
    drawStatusBar();
  }
  return was;
}

// No input for a while: Engaged slows to Watching, then everything goes Idle and dims.
void governor() {
  unsigned long idle = millis() - lastInput;
  int target = speedChoice;
  if (idle >= SLOW_AFTER_MS && target > 1) target = 1;
  if (idle >= SLOW_AFTER_MS + IDLE_AFTER_MS) {
    target = 0;
    if (!dimmed) setBrightness(true);
  }
  if (target != curSpeed) {
    curSpeed = target;
    if (!messageUntil) drawStatusBar();
  }
}

void cycleSpeed() {
  speedChoice = (speedChoice + 1) % 3;
  curSpeed = speedChoice;
  char text[24];
  snprintf(text, sizeof(text), "SPEED: %s", SPEED_NAMES[speedChoice]);
  showMessage(text);
  saveGame();
}

// ---------- Moving between maps ----------
void setView(int m) {
  view = m;
  menuOpen = false;
  drawEverything();
  showMessage(MAP_NAMES[m]);
  saveGame();
}

// One map over. Returns false at the edge of the world.
bool goMap(int dc, int dr) {
  int c = view % 3 + dc, r = view / 3 + dr;
  if (c < 0 || c > 2 || r < 0 || r > 2) {
    showMessage("EDGE OF THE WORLD", 1500, BAD_INK);
    return false;
  }
  setView(r * 3 + c);
  return true;
}

void openWorld(bool hold) {
  if (crawlOpen || menuOpen || gameOver || worldOpen) return;
  messageUntil = 0;
  worldOpen = true;
  worldHold = hold;
  worldSel = view;
  drawWorld();
}

void closeWorld(bool go) {
  if (!worldOpen) return;
  worldOpen = false;
  if (go && worldSel != view) setView(worldSel);
  else drawEverything();
}

// The middle button: a short press acts when it's let go; holding it opens the world view.
unsigned long mDownAt = 0;
bool mHoldFired = false;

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
  bool released = !touching && wasTouching;
  wasTouching = touching;
  if (newTouch) {
    touchStartX = tx;
    touchStartY = touchLastY = ty;
    touchStartMs = millis();
    touchMoved = swipeDone = longDone = touchSwallowed = false;
  }
  int dragY = 0;
  if (touching && !newTouch) {
    if (abs(ty - touchStartY) > 14 || abs(tx - touchStartX) > 14) touchMoved = true;  // allow a little wobble in a tap
    dragY = ty - touchLastY;
    touchLastY = ty;
  }
  bool left = pressed(buttons[0]);
  bool right = pressed(buttons[2]);

  // Middle button: down, short press (on release), hold, and let go after a hold.
  bool mDownEdge = false, middle = false, mHoldStart = false, mHoldEnd = false;
  {
    Button &b = buttons[1];
    bool down = digitalRead(b.pin) == LOW;
    if (down != b.wasDown && millis() - b.changedAt > 30) {
      b.wasDown = down;
      b.changedAt = millis();
      if (down) {
        mDownEdge = true;
        mDownAt = millis();
        mHoldFired = false;
      } else if (mHoldFired) {
        mHoldEnd = true;
      } else {
        middle = true;
      }
    }
    if (b.wasDown && !mHoldFired && millis() - mDownAt >= 450) {
      mHoldFired = true;
      mHoldStart = true;
    }
  }

  // Any input wakes a dimmed or switched-off screen; that first touch or press does nothing else.
  static bool mSwallowed = false;
  if (left || right || mDownEdge || newTouch) {
    if (wake()) {
      left = right = false;
      if (mDownEdge) mSwallowed = true;
      if (newTouch) touchSwallowed = true;
      newTouch = false;
    } else if (mDownEdge) {
      mSwallowed = false;
    }
  }
  if (mSwallowed) {
    middle = mHoldStart = mHoldEnd = false;
    if (!buttons[1].wasDown) mSwallowed = false;
  }
  if (touchSwallowed) {
    newTouch = false;
    released = false;
    touchMoved = true;
  }
  // A tap: the finger lifted without moving. It acts where it first touched.
  bool tapNow = released && !touchMoved && !swipeDone && !longDone;
  if (!setupScreen) governor();

  // While the Wi-Fi setup instructions are showing, any button or tap
  // goes back to the game. The setup network stays up in the background.
  if (setupScreen) {
    if (left || middle || right || newTouch) {
      setupScreen = false;
      if (reportPending) {
        reportPending = false;
        openCrawl(0);
      } else {
        drawEverything();
      }
      lastTick = millis();
    }
    delay(10);
    return;
  }

  // The story crawl: the game waits while it's open.
  if (crawlOpen) {
    unsigned long now = millis();
    if (touchMoved && dragY != 0) {
      crPaused = true;
      crawlScroll(-dragY * 0.6f);  // drag up to move the text on
    }
    if (tapNow) {
      crPaused = !crPaused;
      crDirty = true;
    }
    if (left) { crPaused = true; crawlScroll(-3 * CR_LINE_H); }
    if (right) { crPaused = true; crawlScroll(3 * CR_LINE_H); }
    if (!crPaused) {
      crawlScroll(CR_SPEED * (now - crLastStep) / 1000.0f);
      if (crScroll >= crEnd()) crPaused = true;  // rest at the end
    }
    crLastStep = now;
    if (middle) {
      closeCrawl();
      return;
    }
    if (crDirty && now - crLastDraw >= 30) {
      drawCrawl();
      crDirty = false;
      crLastDraw = now;
    }
    delay(5);
    return;
  }

  // The end screen: M, or a tap at the bottom, starts a new game.
  if (gameOver) {
    if (middle || (tapNow && touchStartY >= 200)) startOver();
    delay(10);
    return;
  }

  // The world view: L / R pick a map, M or letting go of a held M jumps there, a tap picks one.
  if (worldOpen) {
    if (left) { worldSel = (worldSel + 8) % 9; drawWorld(); }
    if (right) { worldSel = (worldSel + 1) % 9; drawWorld(); }
    if (middle || (mHoldEnd && worldHold)) closeWorld(true);
    else if (tapNow) {
      int c = (touchStartX - 6) / 78, r = (touchStartY - 24) / 72;
      if (touchStartX >= 6 && touchStartY >= 24 && c < 3 && r < 3) {
        worldSel = r * 3 + c;
        closeWorld(true);
      } else {
        closeWorld(false);
      }
    }
  } else if (menuOpen) {
    if (left) { menuIndex = (menuIndex + menuCount - 1) % menuCount; drawMenu(); }
    if (right) { menuIndex = (menuIndex + 1) % menuCount; drawMenu(); }
    if (middle) confirmMenu();
    else if (tapNow) {
      int rowTop = menuTop() + 28;
      if (touchStartX >= MENU_X && touchStartX < MENU_X + MENU_W && touchStartY >= rowTop && touchStartY < rowTop + menuCount * MENU_ROW) {
        menuIndex = (touchStartY - rowTop) / MENU_ROW;
        confirmMenu();
      } else {
        closeMenu();
      }
    }
  } else {
    // Holding M, or pressing and holding the top row: the world view.
    if (mHoldStart) openWorld(true);
    else if (touching && !touchMoved && !longDone && touchStartY < GRID_Y * PX && millis() - touchStartMs > 500) {
      longDone = true;
      openWorld(false);
    }
    // Swipe down from the top row: the chronicle.
    else if (touching && !swipeDone && touchStartY < GRID_Y * PX && ty - touchStartY > 40) {
      swipeDone = true;
      openCrawl(1);
      return;
    }
    // Swipe across the grid: the next map slides in, as if you dragged the world.
    else if (touching && !swipeDone && touchStartY >= GRID_Y * PX && (abs(tx - touchStartX) > 40 || abs(ty - touchStartY) > 40)) {
      swipeDone = true;
      int dx = tx - touchStartX, dy = ty - touchStartY;
      if (abs(dx) > abs(dy)) goMap(dx < 0 ? 1 : -1, 0);
      else goMap(0, dy < 0 ? 1 : -1);
    }
    // L from the first plot goes to the map to the west, R from the last goes east.
    if (left) {
      if (selected == 0 && view % 3 > 0) { selected = GRID_N - 1; goMap(-1, 0); }
      else selectPlot((selected + CELLS - 1) % CELLS);
    }
    if (right) {
      if (selected == CELLS - 1 && view % 3 < 2) { selected = CELLS - GRID_N; goMap(1, 0); }
      else selectPlot((selected + 1) % CELLS);
    }
    if (middle) openMenuOrInfo();
    if (tapNow) {
      if (touchStartY < GRID_Y * PX) {
        if (touchStartX >= 200) cycleSpeed();  // the speed icon
      } else {
        int index = plotAt(touchStartX, touchStartY);
        if (index == selected) {
          openMenuOrInfo();
        } else if (index >= 0) {
          selectPlot(index);
          if (view == HOME_MAP) {
            Plot &p = plots[index];
            showMessage(p.building == B_NONE ? TERRAIN_NAMES[p.terrain] : BUILDING_NAMES[p.building]);
          } else {
            showMessage(TERRAIN_NAMES[wildTerrain[view][index]]);
          }
        }
      }
    }
  }

  if (millis() - lastTick >= SPEED_MS[curSpeed]) {
    lastTick = millis();
    gameTick();
  }

  if (messageUntil && millis() > messageUntil) {
    messageUntil = 0;
    drawStatusBar();
  }

  delay(10);
}
