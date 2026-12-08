/*
  Empyr - Step 1: Hello board, with wireless updates
  --------------------------------------------------
  Draws the Empyr home tile in 1-bit pixel art and tests the inputs.

  - Left/right buttons move the selection brackets between plots.
  - The third button shows the name of the selected plot.
  - Tapping the screen selects the plot you touched.
  - Every press shows its GPIO number in the status bar, so we can
    learn which physical button is which.

  Wireless updates (so new versions can come from a phone):
  - First start: the board makes a Wi-Fi network called EMPYR-SETUP.
    Join it from a phone and pick your home Wi-Fi.
  - After that, open http://empyr.local on a phone on the same Wi-Fi.
    That page can install a new version from a file, or from an
    update address (a GitHub release link).
  - Hold the right-hand button (GPIO 4) while plugging in to forget
    the saved Wi-Fi.

  Board:   Waveshare ESP32-S3-Touch-LCD-1.54
  Library: "GFX Library for Arduino" by Moon On Our Nation (v1.6.0)
  Partition scheme must have room for updates:
           "16M Flash (3MB APP/9.9MB FATFS)"
  Pins come from Waveshare's own examples for this board.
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

#define EMPYR_VERSION "0.3.0"

// ---------- Board pins ----------
#define PIN_LCD_DC    45
#define PIN_LCD_CS    21
#define PIN_LCD_SCK   38
#define PIN_LCD_MOSI  39
#define PIN_LCD_RST   40
#define PIN_LCD_BL    46

#define PIN_BTN_BOOT   0   // moves selection left
#define PIN_BTN_PWR    5   // shows the plot's name
#define PIN_BTN_PLUS   4   // moves selection right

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
const int PX = 3;             // one art pixel = 3 x 3 screen pixels

// Layout in art pixels: an 8-pixel status bar, then a 6 x 6 grid of
// 12 x 12 plots starting 4 pixels in from the left.
const int GRID_X = 4;
const int GRID_Y = 8;
const int PLOT = 12;

// ---------- Sprites: 12 x 12, '#' = ink ----------
const char *S_GRASS[12] = {"............", "............", "..#.....#...", ".#.#...#.#..", "............", "............", ".....#......", "....#.#.....", "............", "..#......#..", ".#.#....#.#.", "............"};
const char *S_RIVER[12] = {"............", ".##....##...", "#..#..#..#..", "....##....##", "............", "..##....##..", ".#..#..#..#.", "#....##....#", "............", ".##....##...", "#..#..#..#..", "....##....##"};
const char *S_FOREST[12] = {"............", "...#........", "..###.......", ".#####...#..", "..###...###.", ".#####.#####", "#######.###.", "...#...#####", "...#....#...", "...#....#...", "............", "............"};
const char *S_HILLS[12] = {"............", "............", "............", "....###.....", "...#...#....", "..#.....#...", ".#...###.#..", "#...#...#.#.", "...#.....#.#", "..#.......#.", "............", "............"};
const char *S_MOUNTAIN[12] = {".....#......", "....###.....", "...##.##....", "...#...#....", "..#..#..#...", "..#.#.#.#...", ".#.......#..", ".#..#....#..", "#..#.#....#.", "#.#...#...#.", "############", "............"};
const char *S_TOWN[12] = {"......##....", "......###...", "......#.....", "..#.#.#.#.#.", "..#########.", "...#.....#..", "...#.#.#.#..", "...#.....#..", "...#..#..#..", "...#.###.#..", "..#########.", "............"};
const char *S_HOUSE[12] = {"............", "............", ".....##.....", "....#..#....", "...#....#...", "..#......#..", ".##########.", "..#......#..", "..#.##.#.#..", "..#....#.#..", "..########..", "............"};
const char *S_FARM[12] = {"............", "#.#.#.#.#.#.", "############", "............", ".#.#.#.#.#.#", "############", "............", "#.#.#.#.#.#.", "############", "............", ".#.#.#.#.#.#", "############"};
const char *S_LUMBER[12] = {"............", "..##........", ".####.......", ".###........", "..#.#.......", ".....#......", "......#.....", "............", ".#########..", "#.#.......#.", ".#########..", "............"};
const char *S_LIBRARY[12] = {"............", "......#.....", "....#####...", "..#########.", "............", "..#.#.#.#.#.", "..#.#.#.#.#.", "..#.#.#.#.#.", "..#.#.#.#.#.", "............", ".###########", "............"};
const char *S_WORKER[12] = {"............", "............", "............", ".....##.....", ".....##.....", "....####....", "...#.##.#...", ".....##.....", "....#..#....", "....#..#....", "............", "............"};
const char *S_SOLDIER[12] = {"............", ".........#..", ".....##..#..", ".....##..#..", "....######..", "...#.##..#..", ".....##..#..", "....#..#.#..", "....#..#....", "............", "............", "............"};
const char *S_BRACKET[12] = {"###......###", "#..........#", "#..........#", "............", "............", "............", "............", "............", "............", "#..........#", "#..........#", "###......###"};

enum Kind { GRASS, RIVER, FOREST, HILLS, MOUNTAIN, TOWN, HOUSE, FARM, LUMBER, LIBRARY, WORKER, SOLDIER };
const char **SPRITES[] = {S_GRASS, S_RIVER, S_FOREST, S_HILLS, S_MOUNTAIN, S_TOWN, S_HOUSE, S_FARM, S_LUMBER, S_LIBRARY, S_WORKER, S_SOLDIER};
const char *NAMES[] = {"GRASSLAND", "RIVER", "FOREST", "HILLS", "MOUNTAIN", "TOWN CENTER", "HOUSE", "FARM", "LUMBER CAMP", "LIBRARY", "WORKER", "SOLDIER"};

const uint8_t MAP[6][6] = {
  {FOREST, FOREST, GRASS,  HILLS,   HILLS,  MOUNTAIN},
  {FOREST, LUMBER, GRASS,  WORKER,  HILLS,  MOUNTAIN},
  {GRASS,  HOUSE,  TOWN,   HOUSE,   GRASS,  HILLS},
  {RIVER,  FARM,   WORKER, LIBRARY, GRASS,  GRASS},
  {RIVER,  FARM,   FARM,   GRASS,   FOREST, FOREST},
  {RIVER,  RIVER,  GRASS,  SOLDIER, FOREST, GRASS},
};

// ---------- Status bar icons (5 x 5) and digits (3 x 5) ----------
const char *I_FOOD[5] = {"..#..", ".###.", "..#..", ".###.", "..#.."};
const char *I_MATERIALS[5] = {"#####", "#.#.#", "#####", ".#.#.", "#####"};
const char *I_KNOWLEDGE[5] = {"##.##", "#.#.#", "#.#.#", "#.#.#", "##.##"};
const char *I_PEOPLE[5] = {"..#..", ".###.", "..#..", ".#.#.", ".#.#."};
const char *I_SPEED[5] = {"#..#...", ".#..#..", "..#..#.", ".#..#..", "#..#..."};
const char *DIGITS[10][5] = {
  {"###", "#.#", "#.#", "#.#", "###"}, {".#.", "##.", ".#.", ".#.", "###"},
  {"###", "..#", "###", "#..", "###"}, {"###", "..#", ".##", "..#", "###"},
  {"#.#", "#.#", "###", "..#", "..#"}, {"###", "#..", "###", "..#", "###"},
  {"###", "#..", "###", "#.#", "###"}, {"###", "..#", "..#", ".#.", ".#."},
  {"###", "#.#", "###", "#.#", "###"}, {"###", "#.#", "###", "..#", "###"},
};

// ---------- State ----------
int selected = 3 * 6 + 4;        // plot index 0..35 (row * 6 + col)
unsigned long messageUntil = 0;  // when a status-bar message expires

// Buttons pull their pin LOW when pressed. (Declared up here so Arduino
// knows the Button type before any function uses it.)
struct Button {
  int pin;
  bool wasDown;
  unsigned long changedAt;
};
Button buttons[3] = {{PIN_BTN_BOOT, false, 0}, {PIN_BTN_PWR, false, 0}, {PIN_BTN_PLUS, false, 0}};

// Draw a sprite: each run of '#' in a row becomes one filled rectangle.
void blit(const char *const rows[], int height, int ox, int oy) {
  for (int y = 0; y < height; y++) {
    const char *row = rows[y];
    int len = strlen(row);
    int x = 0;
    while (x < len) {
      if (row[x] == '#') {
        int w = 0;
        while (x + w < len && row[x + w] == '#') w++;
        gfx->fillRect((ox + x) * PX, (oy + y) * PX, w * PX, PX, INK);
        x += w;
      } else {
        x++;
      }
    }
  }
}

void drawNumber(int value, int ox, int oy) {
  char text[6];
  snprintf(text, sizeof(text), "%d", value);
  for (int i = 0; text[i]; i++) blit(DIGITS[text[i] - '0'], 5, ox + i * 4, oy);
}

void drawStatusBar() {
  gfx->fillRect(0, 0, 240, 7 * PX, BG);
  blit(I_FOOD, 5, 4, 1);       drawNumber(42, 10, 1);
  blit(I_MATERIALS, 5, 20, 1); drawNumber(18, 26, 1);
  blit(I_KNOWLEDGE, 5, 36, 1); drawNumber(7, 42, 1);
  blit(I_PEOPLE, 5, 48, 1);    drawNumber(12, 54, 1);
  blit(I_SPEED, 5, 69, 1);
}

void showMessage(const char *text, unsigned long ms = 1500) {
  gfx->fillRect(0, 0, 240, 7 * PX, BG);
  gfx->setTextSize(2);
  gfx->setTextColor(INK);
  gfx->setCursor(12, 3);
  gfx->print(text);
  messageUntil = millis() + ms;
}

void drawPlot(int index) {
  int col = index % 6;
  int row = index / 6;
  int ox = GRID_X + col * PLOT;
  int oy = GRID_Y + row * PLOT;
  gfx->fillRect(ox * PX, oy * PX, PLOT * PX, PLOT * PX, BG);
  blit(SPRITES[MAP[row][col]], 12, ox, oy);
  if (index == selected) blit(S_BRACKET, 12, ox, oy);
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
  for (int i = 0; i < 36; i++) drawPlot(i);
}

// ---------- Buttons ----------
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

// ---------- Touch (CST816S) ----------
bool wasTouching = false;

// Reads one touch point. Returns false when nothing is touching.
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

  drawEverything();
  Serial.printf("Empyr %s\n", EMPYR_VERSION);
  startWifi();
}

void loop() {
  char text[24];

  if (setupMode) dns.processNextRequest();
  server.handleClient();
  if (pendingOnlineUpdate) {
    pendingOnlineUpdate = false;
    runOnlineUpdate();
  }

  int tx, ty;
  bool touching = readTouch(tx, ty);
  bool newTouch = touching && !wasTouching;
  wasTouching = touching;

  // While the Wi-Fi setup instructions are showing, any button or tap
  // goes back to the tile. The setup network stays up in the background.
  if (setupScreen) {
    bool any = newTouch;
    for (auto &b : buttons) any = pressed(b) || any;
    if (any) {
      setupScreen = false;
      drawEverything();
    }
    delay(10);
    return;
  }

  if (pressed(buttons[0])) {
    selectPlot((selected + 35) % 36);
    showMessage("GPIO 0  <");
    Serial.println("Button GPIO 0: move left");
  }
  if (pressed(buttons[2])) {
    selectPlot((selected + 1) % 36);
    showMessage("GPIO 4  >");
    Serial.println("Button GPIO 4: move right");
  }
  if (pressed(buttons[1])) {
    const char *name = NAMES[MAP[selected / 6][selected % 6]];
    snprintf(text, sizeof(text), "%s", name);
    showMessage(text);
    Serial.printf("Button GPIO 5: %s\n", name);
  }

  if (newTouch) {
    Serial.printf("Touch at x=%d y=%d\n", tx, ty);
    int col = (tx - GRID_X * PX) / (PLOT * PX);
    int row = (ty - GRID_Y * PX) / (PLOT * PX);
    if (tx >= GRID_X * PX && ty >= GRID_Y * PX && col >= 0 && col < 6 && row >= 0 && row < 6) {
      selectPlot(row * 6 + col);
      showMessage(NAMES[MAP[row][col]]);
    } else {
      snprintf(text, sizeof(text), "TOUCH %d,%d", tx, ty);
      showMessage(text);
    }
  }

  if (messageUntil && millis() > messageUntil) {
    messageUntil = 0;
    drawStatusBar();
  }

  delay(10);
}
