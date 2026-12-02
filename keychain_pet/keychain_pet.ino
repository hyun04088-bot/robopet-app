#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <time.h>
#include <sys/time.h>
#include <FS.h>
#include <FFat.h>
#include <LovyanGFX.hpp>
#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <BLEHIDDevice.h>

// ============================================================
// 1. Waveshare ESP32-S3-Touch-LCD-1.69 공식 핀맵
// ============================================================
#define PIN_BAT_ADC   1
#define PIN_LCD_DC    4
#define PIN_LCD_CS    5
#define PIN_LCD_CLK   6
#define PIN_LCD_DIN   7
#define PIN_LCD_RST   8
#define PIN_I2C_SCL   10
#define PIN_I2C_SDA   11
#define PIN_TP_RST    13
#define PIN_TP_INT    14
#define PIN_LCD_BL    15
#define PIN_SYS_OUT   40
#define PIN_SYS_EN    41
#define PIN_BUZZER    42

#define CST816T_ADDR  0x15
#define PCF85063_ADDR 0x51
#define QMI8658_ADDR  0x6B

#define MEDIA_SERVICE_UUID  "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define MEDIA_RX_CHAR_UUID  "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define DRAW_RX_CHAR_UUID   "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
#define DRAW_TX_CHAR_UUID   "6E400004-B5A3-F393-E0A9-E50E24DCCA9E"

static const size_t IMG_RAW_SIZE = 240 * 280 * 2;
static const int MAX_PHOTOS = 12;

static const uint8_t BRIGHT_ACTIVE = 200;
static const uint8_t BRIGHT_DIM    = 50;
static const uint8_t BRIGHT_FLASH  = 255;
static const unsigned long DIM_TIMEOUT_MS = 30000;

// ============================================================
// 2. LovyanGFX 디스플레이 드라이버 (ST7789V2, 240x280)
// ============================================================
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel_instance;
  lgfx::Bus_SPI      _bus_instance;
  lgfx::Light_PWM    _light_instance;
public:
  LGFX(void) {
    {
      auto cfg = _bus_instance.config();
      cfg.spi_host    = SPI2_HOST;
      cfg.spi_mode    = 0;
      cfg.freq_write  = 40000000;
      cfg.freq_read   = 16000000;
      cfg.spi_3wire   = true;
      cfg.use_lock    = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk    = PIN_LCD_CLK;
      cfg.pin_mosi    = PIN_LCD_DIN;
      cfg.pin_miso    = -1;
      cfg.pin_dc      = PIN_LCD_DC;
      _bus_instance.config(cfg);
      _panel_instance.setBus(&_bus_instance);
    }
    {
      auto cfg = _panel_instance.config();
      cfg.pin_cs           = PIN_LCD_CS;
      cfg.pin_rst          = PIN_LCD_RST;
      cfg.pin_busy         = -1;
      cfg.panel_width      = 240;
      cfg.panel_height     = 280;
      cfg.offset_x         = 0;
      cfg.offset_y         = 20;
      cfg.offset_rotation  = 0;
      cfg.dummy_read_pixel = 8;
      cfg.dummy_read_bits  = 1;
      cfg.readable         = false;
      cfg.invert           = true;
      cfg.rgb_order        = false;
      cfg.dlen_16bit       = false;
      cfg.bus_shared       = false;
      _panel_instance.config(cfg);
    }
    {
      auto cfg = _light_instance.config();
      cfg.pin_bl      = PIN_LCD_BL;
      cfg.invert      = false;
      cfg.freq        = 44100;
      cfg.pwm_channel = 7;
      _light_instance.config(cfg);
      _panel_instance.setLight(&_light_instance);
    }
    setPanel(&_panel_instance);
  }
};

LGFX tft;
LGFX_Sprite canvas(&tft);
LGFX_Sprite drawBuf(&tft);
LGFX_Sprite photoBuf(&tft);
Preferences prefs;
WebServer server(80);
File uploadPhotoFile;
File uploadVideoFile;

// ============================================================
// 3. 전체 21개 앱 목록 & 상태 변수
// ============================================================
// 3. 전체 20개 앱 목록 & 상태 변수
// ============================================================
const uint32_t EYE_COLORS[6] = {
  0x22E8FF, 0x4ADE80, 0xFB7185, 0xFACC15, 0xC084FC, 0xF8FAFC
};
const uint32_t PEN_COLORS[7] = {
  0x22E8FF, 0xFFFFFF, 0xFB7185, 0xFACC15, 0x4ADE80, 0xC084FC, 0x000000
};
const char* PEN_HEX[7] = {
  "22E8FF", "FFFFFF", "FB7185", "FACC15", "4ADE80", "C084FC", "000000"
};

enum AppMode {
  MODE_LAUNCHER = 0,
  MODE_PET,
  MODE_CAT,
  MODE_CLOCK,
  MODE_PHOTO,
  MODE_COUPLE_MSG,
  MODE_MEMO,
  MODE_MUSIC,
  MODE_SHUTTER,
  MODE_SHORTS,
  MODE_STEP,
  MODE_GAME,
  MODE_CALC,
  MODE_FLASH,
  MODE_WEATHER,
  MODE_BUS,
  MODE_FINDER,
  MODE_TODO,
  MODE_AQUARIUM,
  MODE_NAV,
  MODE_VIDEO,
  MODE_WIFI_SETUP
};
enum Mood { MOOD_NORMAL = 0, MOOD_HAPPY, MOOD_DIZZY, MOOD_SURPRISED, MOOD_GRUMPY };

struct AppItem {
  AppMode mode;
  const char* name;
  uint32_t color;
  uint8_t iconId;
};

static const int TOTAL_LAUNCHER_APPS = 21;
static const int LAUNCHER_PAGES = 4;

static const AppItem LAUNCHER_APPS[TOTAL_LAUNCHER_APPS] = {
  // Page 1 (캐릭터 & 커플 메인)
  { MODE_PET,        "로봇 펫",    0x22E8FF, 0 },
  { MODE_CAT,        "도트·창가냥", 0x5EF9F2, 16 },
  { MODE_CLOCK,      "시계·타이머", 0xFB7185, 1 },
  { MODE_PHOTO,      "포토 앨범",  0xEC4899, 2 },
  { MODE_COUPLE_MSG, "커플 톡톡",  0xF43F5E, 3 },
  { MODE_MEMO,       "커플메모장", 0xFACC15, 4 },
  // Page 2 (리모컨 & 도구 & 10-in-1 오락실)
  { MODE_MUSIC,      "유튜브뮤직", 0xEF4444, 5 },
  { MODE_SHUTTER,    "셀카 셔터",  0x38BDF8, 6 },
  { MODE_SHORTS,     "쇼츠리모컨", 0xFB923C, 7 },
  { MODE_STEP,       "만보기",     0x4ADE80, 8 },
  { MODE_GAME,       "미니오락실", 0xC084FC, 9 },
  { MODE_CALC,       "계산기",     0x60A5FA, 10 },
  // Page 3 (실시간 위젯 & 할일 & 아쿠아리움)
  { MODE_FLASH,      "후레쉬",     0xFDE047, 11 },
  { MODE_WEATHER,    "날씨/온도",  0x38BDF8, 12 },
  { MODE_BUS,        "버스 알림",  0x4ADE80, 13 },
  { MODE_FINDER,     "폰·이어폰",  0xFB7185, 14 },
  { MODE_TODO,       "할일체크",   0x34D399, 17 },
  { MODE_AQUARIUM,   "아쿠아리움", 0x22D3EE, 18 },
  // Page 4 (나침반 길찾기 & 미니영상 & 설정)
  { MODE_NAV,        "나침반내비", 0x22C55E, 19 },
  { MODE_VIDEO,      "미니 영상",  0xF472B6, 20 },
  { MODE_WIFI_SETUP, "Wi-Fi설정",  0x94A3B8, 15 }
};

AppMode appMode = MODE_PET;
int launcherPage = 0;
Mood currentMood = MOOD_NORMAL;
uint8_t eyeColorIdx = 0;
bool soundOn = true;
bool screenAwake = true;
bool isDimmed = false;
unsigned long lastActivityMs = 0;
bool bleConnected = false;

// 시계 & 디데이
bool rtcReady = false;
int ddayYear = 2026, ddayMonth = 1, ddayDay = 1;
String ddayLabel = "우리 함께한 날";

// 만보기 & 게임 최고점
uint32_t stepCount = 0, stepGoal = 8000;
int lastStepYday = -1;
float stepAvgMag = 1.0f;
bool stepArmed = true;
unsigned long lastStepMs = 0, stepResetConfirmMs = 0;
int gameBest = 0;

// 포토 앨범
bool fsReady = false;
bool photoExists[MAX_PHOTOS];
int photoCount = 0;
int currentPhotoSlot = -1;
bool photoSlideshow = false;
unsigned long lastSlideMs = 0;
unsigned long photoHudUntilMs = 0;

// 셀카 셔터
const int SHUTTER_DELAYS[4] = { 0, 3, 5, 10 };
int shutterDelayIdx = 1;
bool shutterCounting = false;
int shutterRemainSec = 0;
unsigned long shutterNextTickMs = 0;
unsigned long shutterFlashUntilMs = 0;

// 커플 상태 톡톡
struct CoupleQuickMsg {
  const char* title;
  const char* sub;
  uint32_t color;
};
static const CoupleQuickMsg COUPLE_MSGS[6] = {
  { "보고싶어", "지금 생각나!", 0xFB7185 },
  { "퇴근 중!", "곧 연락할게", 0x38BDF8 },
  { "밥 먹자!", "배고파요~",   0xFB923C },
  { "사랑해!",  "오늘도 최고", 0xF43F5E },
  { "전화해줘", "목소리 듣고파", 0x4ADE80 },
  { "잘 자요",  "좋은 꿈 꿔",  0xC084FC }
};
int coupleSentIdx = -1;
unsigned long coupleSentUntilMs = 0;
int couplePopupIdx = -1;
unsigned long couplePopupUntilMs = 0;

// 쇼츠 리모컨
bool shortsDragMode = false;
int shortsFlashBtn = -1;
int shortsFlashFrames = 0;

// 메모장 & 그림판
bool hasDrawing = false, memoEditMode = false;
uint8_t memoPenIdx = 0;
unsigned long memoHintUntilMs = 0;
bool wifiLiveDrawActive = false;
unsigned long lastBleDrawMs = 0;

// 계산기
String calcInput = "0", calcExpr = "";
double calcStored = 0.0;
char calcOp = 0;
bool calcNewInput = true, calcError = false;
int calcFlashIdx = -1, calcFlashFrames = 0;
static const char* CALC_KEYS[20] = {
  "C", "<", "%", "/",
  "7", "8", "9", "x",
  "4", "5", "6", "-",
  "1", "2", "3", "+",
  "+/-", "0", ".", "="
};

// 후레쉬
uint8_t flashSubMode = 0;
unsigned long flashHintUntilMs = 0;

// 로봇 눈 & 파티클
float eyeX = 0, eyeY = 0, targetX = 0, targetY = 0;
unsigned long moodEndMs = 0, nextLookMs = 0, nextBlinkMs = 0;
int blinkStage = 0;
float blinkAmt = 0;
int pokeCount = 0;
unsigned long lastPokeMs = 0;
struct Particle { float x, y, vx, vy, life; };
Particle particles[8];

// 유튜브 뮤직
String trackTitle = "유튜브 뮤직 대기 중";
String trackArtist = "블루투스로 연결해 주세요";
bool isPlaying = true, isMuted = false;
float marqueeX = 0;
int btnFlash[6] = {0, 0, 0, 0, 0, 0};

// BLE 스레드 안전 수신 큐
portMUX_TYPE bleMux = portMUX_INITIALIZER_UNLOCKED;
static const int BLE_DRAW_Q_LEN = 16;
char bleDrawQueue[BLE_DRAW_Q_LEN][256];
volatile int drawQHead = 0, drawQTail = 0;
char bleMediaPending[160];
volatile bool hasMediaPending = false;

int topTapCount = 0;
unsigned long lastTopTapMs = 0;

// ============================================================
// 4. 밝기 절전 & 8비트 부저 사운드 큐
// ============================================================
void applyCurrentBrightness() {
  if (!screenAwake) { tft.setBrightness(0); return; }
  if (appMode == MODE_FLASH) { tft.setBrightness(BRIGHT_FLASH); return; }
  tft.setBrightness(isDimmed ? BRIGHT_DIM : BRIGHT_ACTIVE);
}

void markActivity() {
  lastActivityMs = millis();
  screenAwake = true;
  isDimmed = false;
  applyCurrentBrightness();
}

struct Note { uint16_t freq; uint16_t dur; };
Note noteQueue[14];
int noteHead = 0, noteTail = 0;
unsigned long noteEndMs = 0;

void queueNote(uint16_t freq, uint16_t dur) {
  if (!soundOn) return;
  int next = (noteTail + 1) % 14;
  if (next != noteHead) {
    noteQueue[noteTail] = { freq, dur };
    noteTail = next;
  }
}

void updateBuzzer() {
  if (millis() < noteEndMs) return;
  if (noteHead != noteTail) {
    Note n = noteQueue[noteHead];
    noteHead = (noteHead + 1) % 14;
    if (n.freq > 0) tone(PIN_BUZZER, n.freq, n.dur);
    else noTone(PIN_BUZZER);
    noteEndMs = millis() + n.dur + 12;
  }
}

void sfxBoot()        { queueNote(523, 65); queueNote(659, 65); queueNote(784, 110); }
void sfxHappy()       { queueNote(880, 55); queueNote(1174, 65); queueNote(1318, 95); }
void sfxCoupleAlert() { queueNote(784, 70); queueNote(1046, 70); queueNote(1318, 80); queueNote(1568, 130); }
void sfxPoke()        { queueNote(640, 40); queueNote(860, 45); }
void sfxGrumpy()      { queueNote(250, 95); queueNote(190, 130); }
void sfxDizzy()       { queueNote(700, 50); queueNote(500, 50); queueNote(660, 50); queueNote(420, 65); }
void sfxSwipe()       { queueNote(520, 32); queueNote(780, 40); }
void sfxClick()       { queueNote(980, 25); }
void sfxVolUp()       { queueNote(1080, 22); }
void sfxVolDown()     { queueNote(720, 22); }
void sfxCalcEq()      { queueNote(784, 32); queueNote(1046, 50); }
void sfxJump()        { queueNote(660, 24); queueNote(880, 26); }
void sfxScore()       { queueNote(1046, 32); queueNote(1318, 50); }
void sfxCrash()       { queueNote(240, 85); queueNote(150, 150); }
void sfxShutter()     { queueNote(1400, 25); queueNote(0, 15); queueNote(1800, 35); }

// ============================================================
// 5. RTC(PCF85063) & 디데이
// ============================================================
uint8_t bcd2dec(uint8_t v) { return ((v >> 4) * 10) + (v & 0x0F); }
uint8_t dec2bcd(uint8_t v) { return ((v / 10) << 4) | (v % 10); }

long dateToDays(int y, int m, int d) {
  if (m <= 2) { y--; m += 12; }
  return 365L * y + y / 4 - y / 100 + y / 400 + (153L * m - 457) / 5 + d - 306;
}

void setSystemAndRtcTime(int year, int month, int day, int hour, int minute, int second) {
  if (year < 2024 || year > 2099 || month < 1 || month > 12 || day < 1 || day > 31) return;
  struct tm t = {};
  t.tm_year = year - 1900; t.tm_mon = month - 1; t.tm_mday = day;
  t.tm_hour = constrain(hour, 0, 23); t.tm_min = constrain(minute, 0, 59); t.tm_sec = constrain(second, 0, 59);
  time_t epoch = mktime(&t);
  struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
  settimeofday(&tv, nullptr);

  if (rtcReady) {
    struct tm lt;
    localtime_r(&epoch, &lt);
    Wire.beginTransmission(PCF85063_ADDR);
    Wire.write(0x04);
    Wire.write(dec2bcd(lt.tm_sec) & 0x7F);
    Wire.write(dec2bcd(lt.tm_min));
    Wire.write(dec2bcd(lt.tm_hour));
    Wire.write(dec2bcd(lt.tm_mday));
    Wire.write(lt.tm_wday & 0x07);
    Wire.write(dec2bcd(lt.tm_mon + 1));
    Wire.write(dec2bcd((lt.tm_year + 1900) % 100));
    Wire.endTransmission();
  }
}

void initRTC() {
  Wire.beginTransmission(PCF85063_ADDR);
  if (Wire.endTransmission() != 0) { rtcReady = false; return; }
  rtcReady = true;
  Wire.beginTransmission(PCF85063_ADDR);
  Wire.write(0x00); Wire.write(0x00);
  Wire.endTransmission();

  Wire.beginTransmission(PCF85063_ADDR);
  Wire.write(0x04);
  if (Wire.endTransmission(false) == 0 && Wire.requestFrom(PCF85063_ADDR, 7) == 7) {
    int sec = bcd2dec(Wire.read() & 0x7F);
    int min = bcd2dec(Wire.read() & 0x7F);
    int hour = bcd2dec(Wire.read() & 0x3F);
    int day = bcd2dec(Wire.read() & 0x3F);
    Wire.read();
    int mon = bcd2dec(Wire.read() & 0x1F);
    int year = 2000 + bcd2dec(Wire.read());
    if (year >= 2024 && year <= 2099 && mon >= 1 && mon <= 12 && day >= 1 && day <= 31) {
      struct tm t = {};
      t.tm_year = year - 1900; t.tm_mon = mon - 1; t.tm_mday = day;
      t.tm_hour = hour; t.tm_min = min; t.tm_sec = sec;
      time_t epoch = mktime(&t);
      struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
      settimeofday(&tv, nullptr);
    }
  }
}

bool getNowTm(struct tm &out) {
  time_t now = time(nullptr);
  localtime_r(&now, &out);
  return (out.tm_year + 1900 >= 2024);
}

// ============================================================
// 6. 포토 앨범(FFat) & 그림판 저장/로드
// ============================================================
void drawBrushLine(int x0, int y0, int x1, int y1, int r, uint32_t col) {
  if (r <= 1) { drawBuf.drawLine(x0, y0, x1, y1, col); return; }
  int dx = x1 - x0, dy = y1 - y0;
  int steps = max(abs(dx), abs(dy));
  int stepInc = max(1, r / 2);
  if (steps == 0) { drawBuf.fillCircle(x0, y0, r, col); return; }
  for (int i = 0; i <= steps; i += stepInc) {
    drawBuf.fillCircle(x0 + (dx * i) / steps, y0 + (dy * i) / steps, r, col);
  }
  drawBuf.fillCircle(x1, y1, r, col);
}

void loadDrawing() {
  drawBuf.fillScreen(TFT_BLACK);
  hasDrawing = false;
  if (!fsReady || !FFat.exists("/drawing.raw")) return;
  File f = FFat.open("/drawing.raw", FILE_READ);
  if (!f) return;
  if (f.size() == IMG_RAW_SIZE) {
    f.read((uint8_t*)drawBuf.getBuffer(), IMG_RAW_SIZE);
    hasDrawing = true;
  }
  f.close();
}

bool saveDrawing() {
  if (!fsReady) return false;
  File f = FFat.open("/drawing.raw", FILE_WRITE);
  if (!f) return false;
  size_t w = f.write((uint8_t*)drawBuf.getBuffer(), IMG_RAW_SIZE);
  f.close();
  if (w == IMG_RAW_SIZE) { hasDrawing = true; return true; }
  return false;
}

bool loadPhotoSlot(int slot) {
  if (!fsReady || slot < 0 || slot >= MAX_PHOTOS) return false;
  char path[24];
  snprintf(path, sizeof(path), "/photo_%d.raw", slot);
  if (!FFat.exists(path)) return false;
  File f = FFat.open(path, FILE_READ);
  if (!f || f.size() != IMG_RAW_SIZE) { if (f) f.close(); return false; }

  uint16_t lineBuf[240];
  for (int y = 0; y < 280; y++) {
    f.read((uint8_t*)lineBuf, 480);
    photoBuf.pushImage(0, y, 240, 1, (const lgfx::rgb565_t*)lineBuf);
  }
  f.close();
  currentPhotoSlot = slot;
  return true;
}

void scanPhotos() {
  photoCount = 0;
  int firstValid = -1;
  for (int i = 0; i < MAX_PHOTOS; i++) {
    char path[24];
    snprintf(path, sizeof(path), "/photo_%d.raw", i);
    photoExists[i] = false;
    if (fsReady && FFat.exists(path)) {
      File f = FFat.open(path, FILE_READ);
      if (f && f.size() == IMG_RAW_SIZE) {
        photoExists[i] = true;
        photoCount++;
        if (firstValid < 0) firstValid = i;
      }
      if (f) f.close();
    }
  }
  if (photoCount == 0) {
    currentPhotoSlot = -1;
    photoBuf.fillScreen(TFT_BLACK);
  } else if (currentPhotoSlot < 0 || !photoExists[currentPhotoSlot]) {
    loadPhotoSlot(firstValid);
  }
}

void stepPhoto(int dir) {
  if (photoCount <= 0) return;
  int idx = (currentPhotoSlot < 0) ? 0 : currentPhotoSlot;
  for (int k = 0; k < MAX_PHOTOS; k++) {
    idx = (idx + dir + MAX_PHOTOS) % MAX_PHOTOS;
    if (photoExists[idx]) {
      loadPhotoSlot(idx);
      return;
    }
  }
}

// ============================================================
// 7. BLE HID (미디어/볼륨/셔터 + 마우스 쇼츠 리모컨) & 앱 브릿지
// ============================================================
BLEHIDDevice* hid = nullptr;
BLECharacteristic* inputMedia = nullptr;
BLECharacteristic* inputMouse = nullptr;
BLECharacteristic* drawTxChar = nullptr;

static const uint8_t HID_REPORT_MAP[] = {
  0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01,
  0x85, 0x01, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x06,
  0x09, 0xCD, 0x09, 0xB5, 0x09, 0xB6, 0x09, 0xE2, 0x09, 0xE9, 0x09, 0xEA,
  0x81, 0x02, 0x95, 0x02, 0x81, 0x03, 0xC0,
  0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,
  0x85, 0x02, 0x09, 0x01, 0xA1, 0x00,
  0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
  0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x03,
  0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
  0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
  0xC0, 0xC0
};

class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    bleConnected = true;
    if (inputMedia) {
      BLE2902* d = (BLE2902*)inputMedia->getDescriptorByUUID(BLEUUID((uint16_t)0x2902));
      if (d) d->setNotifications(true);
    }
    if (inputMouse) {
      BLE2902* d = (BLE2902*)inputMouse->getDescriptorByUUID(BLEUUID((uint16_t)0x2902));
      if (d) d->setNotifications(true);
    }
  }
  void onDisconnect(BLEServer* pServer) override {
    bleConnected = false;
    BLEDevice::startAdvertising();
  }
};

class MediaRxCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* pCharacteristic) override {
    String val = pCharacteristic->getValue();
    size_t len = min((size_t)val.length(), (size_t)(sizeof(bleMediaPending) - 1));
    if (len == 0) return;
    portENTER_CRITICAL(&bleMux);
    memcpy(bleMediaPending, val.c_str(), len);
    bleMediaPending[len] = '\0';
    hasMediaPending = true;
    portEXIT_CRITICAL(&bleMux);
  }
};

class DrawRxCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* pCharacteristic) override {
    String val = pCharacteristic->getValue();
    size_t len = min((size_t)val.length(), (size_t)255);
    if (len == 0) return;
    portENTER_CRITICAL(&bleMux);
    int nextTail = (drawQTail + 1) % BLE_DRAW_Q_LEN;
    if (nextTail != drawQHead) {
      memcpy(bleDrawQueue[drawQTail], val.c_str(), len);
      bleDrawQueue[drawQTail][len] = '\0';
      drawQTail = nextTail;
    }
    portEXIT_CRITICAL(&bleMux);
  }
};

void startBLE() {
  BLEDevice::init("RoboPet Keychain");
  BLEDevice::setMTU(250);
  BLEServer* pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  hid = new BLEHIDDevice(pServer);
  inputMedia = hid->inputReport(1);
  inputMouse = hid->inputReport(2);
  hid->manufacturer()->setValue("Waveshare");
  hid->pnp(0x02, 0xe502, 0xa111, 0x0220);
  hid->hidInfo(0x00, 0x01);

  BLESecurity* pSecurity = new BLESecurity();
  pSecurity->setAuthenticationMode(ESP_LE_AUTH_BOND);
  pSecurity->setCapability(ESP_IO_CAP_NONE);
  pSecurity->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);

  hid->reportMap((uint8_t*)HID_REPORT_MAP, sizeof(HID_REPORT_MAP));
  hid->startServices();
  hid->setBatteryLevel(90);

  BLEService* customSvc = pServer->createService(MEDIA_SERVICE_UUID);
  BLECharacteristic* mediaRxChar = customSvc->createCharacteristic(
    MEDIA_RX_CHAR_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  mediaRxChar->setCallbacks(new MediaRxCallbacks());

  BLECharacteristic* drawRxChar = customSvc->createCharacteristic(
    DRAW_RX_CHAR_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  drawRxChar->setCallbacks(new DrawRxCallbacks());

  drawTxChar = customSvc->createCharacteristic(DRAW_TX_CHAR_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  drawTxChar->addDescriptor(new BLE2902());
  customSvc->start();

  BLEAdvertising* pAdv = pServer->getAdvertising();
  pAdv->setAppearance(GENERIC_HID);
  pAdv->addServiceUUID(hid->hidService()->getUUID());
  pAdv->addServiceUUID(MEDIA_SERVICE_UUID);
  pAdv->setScanResponse(true);
  pAdv->start();
}

void sendMediaKey(uint8_t mask) {
  if (!bleConnected || !inputMedia) return;
  uint8_t r[1] = { mask };
  inputMedia->setValue(r, 1); inputMedia->notify();
  delay(25);
  r[0] = 0x00;
  inputMedia->setValue(r, 1); inputMedia->notify();
}

void sendMouseReport(uint8_t btns, int8_t dx, int8_t dy, int8_t wheel) {
  if (!bleConnected || !inputMouse) return;
  uint8_t r[4] = { btns, (uint8_t)dx, (uint8_t)dy, (uint8_t)wheel };
  inputMouse->setValue(r, 4);
  inputMouse->notify();
}

void sendShortsNav(bool nextVideo) {
  if (!shortsDragMode) {
    sendMouseReport(0, 0, 0, nextVideo ? -6 : 6);
  } else {
    int8_t stepY = nextVideo ? -38 : 38;
    sendMouseReport(1, 0, 0, 0); delay(20);
    for (int i = 0; i < 5; i++) { sendMouseReport(1, 0, stepY, 0); delay(18); }
    sendMouseReport(0, 0, 0, 0); delay(25);
    for (int i = 0; i < 5; i++) { sendMouseReport(0, 0, -stepY, 0); delay(12); }
  }
}

void sendShortsLike() {
  sendMouseReport(1, 0, 0, 0); delay(25);
  sendMouseReport(0, 0, 0, 0); delay(60);
  sendMouseReport(1, 0, 0, 0); delay(25);
  sendMouseReport(0, 0, 0, 0);
}

void sendBleDrawMsg(const char* msg) {
  if (!bleConnected || !drawTxChar) return;
  drawTxChar->setValue((uint8_t*)msg, strlen(msg));
  drawTxChar->notify();
}

// ============================================================
// 8. 터치(CST816T), IMU(QMI8658) & 계산기 로직
// ============================================================
bool imuReady = false;
float imuAx = 0.0f, imuAy = 0.0f;

void i2cWriteReg(uint8_t addr, uint8_t reg, uint8_t val) {
  Wire.beginTransmission(addr); Wire.write(reg); Wire.write(val); Wire.endTransmission();
}

void initI2CPeripherals() {
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);
  pinMode(PIN_TP_RST, OUTPUT);
  pinMode(PIN_TP_INT, INPUT_PULLUP);
  digitalWrite(PIN_TP_RST, LOW); delay(10);
  digitalWrite(PIN_TP_RST, HIGH); delay(50);

  initRTC();

  Wire.beginTransmission(QMI8658_ADDR);
  Wire.write(0x00);
  if (Wire.endTransmission(false) == 0 && Wire.requestFrom(QMI8658_ADDR, 1) == 1) {
    if (Wire.read() == 0x05) {
      i2cWriteReg(QMI8658_ADDR, 0x02, 0x60);
      i2cWriteReg(QMI8658_ADDR, 0x03, 0x25);
      i2cWriteReg(QMI8658_ADDR, 0x08, 0x01);
      imuReady = true;
    }
  }
}

bool readTouch(int &tx, int &ty) {
  Wire.beginTransmission(CST816T_ADDR);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(CST816T_ADDR, 5) < 5) return false;
  uint8_t f = Wire.read();
  uint8_t xh = Wire.read(), xl = Wire.read(), yh = Wire.read(), yl = Wire.read();
  if (f == 0) return false;
  tx = ((xh & 0x0F) << 8) | xl;
  ty = ((yh & 0x0F) << 8) | yl;
  return true;
}

void pollIMU() {
  static unsigned long lastImuMs = 0, lastShakeMs = 0;
  if (!imuReady || millis() - lastImuMs < 50) return;
  lastImuMs = millis();

  Wire.beginTransmission(QMI8658_ADDR); Wire.write(0x35);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(QMI8658_ADDR, 6) < 6) return;
  int16_t ax = (int16_t)(Wire.read() | (Wire.read() << 8));
  int16_t ay = (int16_t)(Wire.read() | (Wire.read() << 8));
  int16_t az = (int16_t)(Wire.read() | (Wire.read() << 8));
  imuAx = ax / 4096.0f;
  imuAy = ay / 4096.0f;
  float mag = sqrtf(imuAx * imuAx + imuAy * imuAy + (az / 4096.0f) * (az / 4096.0f));

  stepAvgMag = stepAvgMag * 0.90f + mag * 0.10f;
  float dyn = mag - stepAvgMag;
  if (dyn < 0.08f) stepArmed = true;
  else if (stepArmed && dyn > 0.26f && dyn < 1.15f && millis() - lastStepMs > 300) {
    stepArmed = false; lastStepMs = millis(); stepCount++;
    if (stepCount % 10 == 0) prefs.putUInt("steps", stepCount);
  }
  struct tm nowTm;
  if (getNowTm(nowTm)) {
    if (lastStepYday != -1 && lastStepYday != nowTm.tm_yday) {
      stepCount = 0; prefs.putUInt("steps", 0); prefs.putInt("st_day", nowTm.tm_yday);
    }
    if (lastStepYday != nowTm.tm_yday) { lastStepYday = nowTm.tm_yday; prefs.putInt("st_day", lastStepYday); }
  }

  if (appMode == MODE_PET && fabsf(mag - 1.0f) > 1.35f && millis() - lastShakeMs > 1800) {
    lastShakeMs = millis();
    markActivity();
    currentMood = MOOD_DIZZY;
    moodEndMs = millis() + 2600;
    sfxDizzy();
  }
}

int readBatteryPercent() {
  uint32_t mv = analogReadMilliVolts(PIN_BAT_ADC) * 3;
  if (mv < 3300) return 0;
  if (mv > 4180) return 100;
  return map(mv, 3300, 4180, 0, 100);
}

void spawnParticles(int count) {
  for (int i = 0; i < 8 && count > 0; i++) {
    if (particles[i].life <= 0) {
      particles[i] = { (float)random(45, 195), (float)random(110, 175),
                       (random(-10, 11)) * 0.08f, -1.0f - (random(0, 10) * 0.08f), 1.0f };
      count--;
    }
  }
}

void setMood(Mood m, unsigned long durMs) {
  currentMood = m;
  moodEndMs = (m == MOOD_NORMAL) ? 0 : millis() + durMs;
  if (m == MOOD_HAPPY) { spawnParticles(5); sfxHappy(); }
  else if (m == MOOD_SURPRISED) sfxPoke();
  else if (m == MOOD_GRUMPY) sfxGrumpy();
  else if (m == MOOD_DIZZY) sfxDizzy();
}

String formatCalcNumber(double v) {
  if (isnan(v) || isinf(v)) { calcError = true; return "Error"; }
  if (fabs(v) < 1e-10) v = 0.0;
  char buf[32];
  if (fabs(v) >= 1e9 || (fabs(v) > 0 && fabs(v) < 1e-5)) { snprintf(buf, sizeof(buf), "%.4e", v); return String(buf); }
  snprintf(buf, sizeof(buf), "%.6f", v);
  String s(buf);
  if (s.indexOf('.') >= 0) { while (s.endsWith("0")) s.remove(s.length() - 1); if (s.endsWith(".")) s.remove(s.length() - 1); }
  return s.length() > 11 ? s.substring(0, 11) : s;
}

double evalCalcOp(double a, double b, char op) {
  if (op == '+') return a + b;
  if (op == '-') return a - b;
  if (op == 'x') return a * b;
  if (op == '/') { if (fabs(b) < 1e-12) { calcError = true; return 0.0; } return a / b; }
  return b;
}

void pressCalcKey(int idx) {
  calcFlashIdx = idx; calcFlashFrames = 6;
  const char* k = CALC_KEYS[idx];
  if (calcError && strcmp(k, "C") != 0) { calcInput = "0"; calcExpr = ""; calcStored = 0; calcOp = 0; calcNewInput = true; calcError = false; }
  if (strcmp(k, "C") == 0) { calcInput = "0"; calcExpr = ""; calcStored = 0; calcOp = 0; calcNewInput = true; calcError = false; sfxClick(); return; }
  if (strcmp(k, "<") == 0) { if (!calcNewInput) { calcInput = calcInput.length() > 1 ? calcInput.substring(0, calcInput.length() - 1) : "0"; if (calcInput == "-") calcInput = "0"; } sfxClick(); return; }
  if (strcmp(k, "+/-") == 0) { if (calcInput != "0") calcInput = calcInput.startsWith("-") ? calcInput.substring(1) : "-" + calcInput; sfxClick(); return; }
  if (strcmp(k, "%") == 0) { calcInput = formatCalcNumber(calcInput.toDouble() / 100.0); calcNewInput = true; sfxClick(); return; }
  if ((k[0] >= '0' && k[0] <= '9') || k[0] == '.') {
    if (calcNewInput) { calcInput = (k[0] == '.') ? "0." : String(k); calcNewInput = false; }
    else {
      if (k[0] == '.' && calcInput.indexOf('.') >= 0) { sfxClick(); return; }
      if (calcInput.length() < 10) calcInput = (calcInput == "0" && k[0] != '.') ? String(k) : (calcInput + k);
    }
    sfxClick(); return;
  }
  if (k[0] == '+' || k[0] == '-' || k[0] == 'x' || k[0] == '/') {
    double cur = calcInput.toDouble();
    if (calcOp != 0 && !calcNewInput) { calcStored = evalCalcOp(calcStored, cur, calcOp); calcInput = formatCalcNumber(calcStored); }
    else calcStored = cur;
    calcOp = k[0]; calcExpr = formatCalcNumber(calcStored) + " " + String(k); calcNewInput = true; sfxClick(); return;
  }
  if (k[0] == '=') {
    if (calcOp != 0) {
      double cur = calcInput.toDouble();
      double res = evalCalcOp(calcStored, cur, calcOp);
      calcExpr = formatCalcNumber(calcStored) + " " + String(calcOp) + " " + formatCalcNumber(cur) + " =";
      calcInput = formatCalcNumber(res); calcStored = res; calcOp = 0; calcNewInput = true;
    }
    sfxCalcEq();
  }
}

void updateShutterTimer() {
  if (!shutterCounting) return;
  if (millis() >= shutterNextTickMs) {
    shutterRemainSec--;
    if (shutterRemainSec <= 0) {
      shutterCounting = false;
      shutterFlashUntilMs = millis() + 200;
      sfxShutter();
      sendMediaKey(0x10);
    } else {
      shutterNextTickMs = millis() + 1000;
      queueNote(shutterRemainSec == 1 ? 1320 : 880, 70);
    }
  }
}

// ============================================================
// 9. 상단 상태바 전방 선언 & 모든 모듈 포함
// ============================================================
void drawStatusBar(bool showBackBtn);
void enterWifiSetupMode();

#include "minigames.h"
#include "live_widgets.h"
#include "window_cat.h"
#include "robot_styles.h"
#include "smart_companion.h"
#include "nav_aquarium.h"
#include "video_frame.h"

// ============================================================
// 10. BLE 수신 명령 처리
// ============================================================
void processBleIncoming() {
  if (hasMediaPending) {
    char buf[160];
    portENTER_CRITICAL(&bleMux);
    strncpy(buf, bleMediaPending, sizeof(buf) - 1); buf[sizeof(buf) - 1] = '\0';
    hasMediaPending = false;
    portEXIT_CRITICAL(&bleMux);
    String val(buf); val.trim();
    if (val.length() > 0) {
      int sep = val.indexOf('|');
      trackTitle = sep > 0 ? val.substring(0, sep) : val;
      trackArtist = sep > 0 ? val.substring(sep + 1) : "YouTube Music";
      marqueeX = 0; isPlaying = true;
    }
  }

  while (drawQHead != drawQTail) {
    char cmd[256];
    portENTER_CRITICAL(&bleMux);
    strncpy(cmd, bleDrawQueue[drawQHead], sizeof(cmd) - 1); cmd[sizeof(cmd) - 1] = '\0';
    drawQHead = (drawQHead + 1) % BLE_DRAW_Q_LEN;
    portEXIT_CRITICAL(&bleMux);

    if (lwProcessBle(cmd)) continue;
    if (scProcessBle(cmd)) continue;
    if (naProcessBle(cmd)) continue;

    if (cmd[0] == 'C') {
      drawBuf.fillScreen(TFT_BLACK); hasDrawing = false; memoEditMode = false;
      appMode = MODE_MEMO; markActivity(); sfxClick();
    } else if (cmd[0] == 'S') {
      if (saveDrawing()) sfxHappy();
      markActivity();
    } else if (cmd[0] == 'H') {
      memoEditMode = false; appMode = MODE_PET; markActivity(); setMood(MOOD_HAPPY, 4500);
    } else if (cmd[0] == 'Q' && cmd[1] == ':') {
      int idx = constrain(atoi(cmd + 2), 0, 5);
      couplePopupIdx = idx;
      couplePopupUntilMs = millis() + 8000;
      markActivity();
      spawnParticles(6);
      sfxCoupleAlert();
    } else if (cmd[0] == 'T' && cmd[1] == ':') {
      int y=0, m=0, d=0, hh=0, mm=0, ss=0;
      if (sscanf(cmd + 2, "%d,%d,%d,%d,%d,%d", &y, &m, &d, &hh, &mm, &ss) == 6) {
        setSystemAndRtcTime(y, m, d, hh, mm, ss); sfxClick();
      }
    } else if (cmd[0] == 'Y' && cmd[1] == ':') {
      String s(cmd + 2);
      int c1 = s.indexOf(','), c2 = s.indexOf(',', c1 + 1), c3 = s.indexOf(',', c2 + 1);
      if (c1 > 0 && c2 > c1) {
        ddayYear = constrain((int)s.substring(0, c1).toInt(), 1990, 2099);
        ddayMonth = constrain((int)s.substring(c1 + 1, c2).toInt(), 1, 12);
        ddayDay = constrain((int)(c3 > c2 ? s.substring(c2 + 1, c3) : s.substring(c2 + 1)).toInt(), 1, 31);
        if (c3 > c2 && c3 + 1 < (int)s.length()) { ddayLabel = s.substring(c3 + 1); ddayLabel.trim(); }
        prefs.putInt("dd_y", ddayYear); prefs.putInt("dd_m", ddayMonth);
        prefs.putInt("dd_d", ddayDay); prefs.putString("dd_lbl", ddayLabel);
        appMode = MODE_CLOCK; markActivity(); sfxHappy();
      }
    } else if (cmd[0] == 'G' && cmd[1] == ':') {
      uint32_t g = (uint32_t)atol(cmd + 2);
      if (g >= 500 && g <= 50000) { stepGoal = g; prefs.putUInt("st_goal", stepGoal); sfxClick(); }
    } else if (cmd[0] == 'D' && cmd[1] == ':') {
      String s(cmd + 2);
      int p1 = s.indexOf(','), p2 = s.indexOf(',', p1 + 1);
      if (p1 > 0 && p2 > p1) {
        uint32_t col = (uint32_t)strtoul(s.substring(0, p1).c_str(), nullptr, 16);
        int r = constrain((int)s.substring(p1 + 1, p2).toInt(), 1, 12);
        String segs = s.substring(p2 + 1);
        int pos = 0;
        while (pos < (int)segs.length()) {
          int semi = segs.indexOf(';', pos);
          if (semi < 0) semi = segs.length();
          String seg = segs.substring(pos, semi); pos = semi + 1;
          int c1 = seg.indexOf(','), c2 = seg.indexOf(',', c1 + 1), c3 = seg.indexOf(',', c2 + 1);
          if (c1 > 0 && c2 > c1 && c3 > c2) {
            drawBrushLine(constrain((int)seg.substring(0, c1).toInt(), 0, 239),
                          constrain((int)seg.substring(c1 + 1, c2).toInt(), 0, 279),
                          constrain((int)seg.substring(c2 + 1, c3).toInt(), 0, 239),
                          constrain((int)seg.substring(c3 + 1).toInt(), 0, 279), r, col);
          }
        }
        hasDrawing = true; memoEditMode = false; appMode = MODE_MEMO; markActivity();
        if (millis() - lastBleDrawMs > 5000) sfxHappy();
        lastBleDrawMs = millis();
      }
    }
  }
}

// ============================================================
// 11. Wi-Fi 컨트롤 센터 (그림판 · 포토 · 미니영상 · 설정 · OTA)
// ============================================================
static const char WIFI_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="ko">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>RoboPet 컨트롤</title>
<style>
  * { box-sizing:border-box; -webkit-tap-highlight-color:transparent; }
  body { margin:0; padding:12px; font-family:-apple-system,sans-serif; background:#0b0f19; color:#f1f5f9; max-width:440px; margin:auto; }
  h1 { margin:0 0 10px; font-size:1.1rem; text-align:center; color:#38bdf8; }
  .tabs { display:grid; grid-template-columns:repeat(5,1fr); gap:4px; margin-bottom:10px; }
  .tab { padding:9px 2px; border:none; border-radius:10px; background:#1e293b; color:#94a3b8; font-weight:700; font-size:0.72rem; cursor:pointer; }
  .tab.on { background:#0284c7; color:#fff; }
  .panel { display:none; background:#151c2c; border:1px solid #263147; border-radius:16px; padding:13px; }
  .panel.on { display:block; }
  .pad-wrap { display:flex; justify-content:center; margin-bottom:10px; }
  canvas { width:240px; height:280px; background:#000; border-radius:34px; border:3px solid #334155; touch-action:none; }
  .palette { display:flex; justify-content:center; gap:7px; flex-wrap:wrap; margin-bottom:8px; }
  .sw { width:28px; height:28px; border-radius:50%; border:2px solid #334155; cursor:pointer; }
  .sw.on { border-color:#fff; transform:scale(1.15); }
  .row { display:flex; align-items:center; gap:8px; margin:7px 0; font-size:0.82rem; }
  .btns { display:grid; grid-template-columns:1fr 1fr; gap:8px; margin-top:8px; }
  button.act, select, input[type=file], input[type=text], input[type=date], input[type=number] {
    width:100%; padding:10px; border-radius:10px; border:1px solid #334155; background:#0f172a; color:#fff; font-size:0.86rem; font-weight:600;
  }
  button.act { font-weight:700; cursor:pointer; }
  button.primary { background:#0284c7; border:none; }
  button.pink { background:#db2777; border:none; }
  button.green { background:#16a34a; border:none; }
  button.red { background:#e11d48; border:none; }
  button.gray { background:#334155; border:none; }
  .msg { text-align:center; font-size:0.78rem; color:#7dd3fc; min-height:18px; margin-top:6px; line-height:1.4; }
  label { display:block; font-size:0.8rem; color:#94a3b8; margin:9px 0 4px; }
  .pbar { width:100%; height:8px; background:#0f172a; border-radius:99px; overflow:hidden; margin-top:8px; display:none; }
  .pbar-fill { height:100%; width:0%; background:#f472b6; transition:width 0.1s; }
</style>
</head>
<body>
  <h1>🤖 RoboPet 컨트롤</h1>
  <div class="tabs">
    <button class="tab on" onclick="openTab(0,this)">🎨 그림</button>
    <button class="tab" onclick="openTab(1,this)">📸 포토</button>
    <button class="tab" onclick="openTab(2,this)">🎬 영상</button>
    <button class="tab" onclick="openTab(3,this)">⚙️ 설정</button>
    <button class="tab" onclick="openTab(4,this)">⚡ OTA</button>
  </div>
  <div class="panel on" id="p0">
    <div class="pad-wrap"><canvas id="pad" width="240" height="280"></canvas></div>
    <div class="palette">
      <button class="sw on" data-c="22E8FF" style="background:#22E8FF"></button>
      <button class="sw" data-c="FFFFFF" style="background:#FFFFFF"></button>
      <button class="sw" data-c="FB7185" style="background:#FB7185"></button>
      <button class="sw" data-c="FACC15" style="background:#FACC15"></button>
      <button class="sw" data-c="4ADE80" style="background:#4ADE80"></button>
      <button class="sw" data-c="C084FC" style="background:#C084FC"></button>
      <button class="sw" data-c="FB923C" style="background:#FB923C"></button>
      <button class="sw" data-c="000000" style="background:#000000"></button>
    </div>
    <div class="row"><span>펜 굵기</span><input type="range" id="penR" min="1" max="10" value="4" style="flex:1"><span id="penVal">4px</span></div>
    <div class="btns">
      <button class="act gray" onclick="clearPad()">🗑️ 지우기</button>
      <button class="act green" onclick="savePad()">💾 저장</button>
    </div>
    <div class="msg" id="drawMsg">그리면 키링에 실시간으로 뜹니다!</div>
  </div>
  <div class="panel" id="p1">
    <p style="font-size:0.8rem;color:#94a3b8;margin-top:0;">폰 갤러리 사진을 고르면 자동으로 240×280 고화질로 맞춰 최대 12장 저장합니다!</p>
    <label>저장할 사진 슬롯 선택</label>
    <select id="photoSlot"></select>
    <label>사진 선택 (JPG / PNG)</label>
    <input type="file" id="photoFile" accept="image/*" onchange="previewPhoto(this)">
    <div class="pad-wrap" style="margin-top:10px;"><canvas id="photoPrev" width="240" height="280"></canvas></div>
    <div class="btns">
      <button class="act pink" onclick="uploadPhoto()">📤 키링에 올리기</button>
      <button class="act gray" onclick="deletePhoto()">🗑️ 슬롯 삭제</button>
    </div>
    <div class="msg" id="photoMsg">사진을 선택하면 미리보기가 뜹니다!</div>
  </div>
  <div class="panel" id="p2">
    <p style="font-size:0.78rem;color:#94a3b8;margin-top:0;">갤러리 짧은 동영상(MP4/MOV)을 고르면 <b>자동으로 무음 루프 영상으로 변환</b>해 키링에 저장합니다! (최대 2개 슬롯)</p>
    <label>저장할 영상 슬롯</label>
    <select id="vidSlot"></select>
    <label>변환 길이 & 부드러움</label>
    <select id="vidQuality">
      <option value="8,10">표준 (최대 8초 · 10fps 추천)</option>
      <option value="11,8">길게 (최대 11초 · 8fps)</option>
      <option value="6,14">부드럽게 (최대 6초 · 14fps)</option>
    </select>
    <label>동영상 파일 선택 (MP4 / WEBM)</label>
    <input type="file" id="vidFile" accept="video/*" onchange="loadVideoFile(this)">
    <video id="vidSrc" muted playsinline style="display:none;"></video>
    <div class="pad-wrap" style="margin-top:10px;"><canvas id="vidPrev" width="120" height="140" style="width:180px;height:210px;"></canvas></div>
    <div class="pbar" id="vidBarWrap"><div class="pbar-fill" id="vidBarFill"></div></div>
    <div class="btns">
      <button class="act pink" id="btnVidUpload" onclick="convertAndUploadVideo()">🎬 변환 & 키링 업로드</button>
      <button class="act gray" onclick="deleteVideo()">🗑️ 슬롯 삭제</button>
    </div>
    <div class="msg" id="vidMsg">동영상을 선택하면 첫 화면이 미리 표시됩니다.</div>
  </div>
  <div class="panel" id="p3">
    <form action="/save" method="POST" onsubmit="fillNowTime()">
      <input type="hidden" name="nowtime" id="nowtime">
      <label>로봇 눈 & 게임 색상</label>
      <select name="color" id="selColor">
        <option value="0">시안 블루</option><option value="1">네온 민트</option>
        <option value="2">코랄 핑크</option><option value="3">레몬 옐로우</option>
        <option value="4">사이버 퍼플</option><option value="5">퓨어 화이트</option>
      </select>
      <label>8비트 부저 소리</label>
      <select name="sound" id="selSound"><option value="1">켜기 (ON)</option><option value="0">끄기 (OFF)</option></select>
      <label>💖 커플 디데이 날짜</label>
      <input type="date" name="dday" id="inDday">
      <label>💖 디데이 문구</label>
      <input type="text" name="dlabel" id="inDlabel" maxlength="20">
      <label>👟 만보기 하루 목표</label>
      <input type="number" name="goal" id="inGoal" min="500" max="50000" step="500" value="8000">
      <button class="act primary" style="margin-top:12px" type="submit">저장 + 시간 동기화 후 재부팅</button>
    </form>
  </div>
  <div class="panel" id="p4">
    <p style="font-size:0.8rem;color:#94a3b8;margin-top:0;"><b>2_WIFI_OTA_UPDATE.bin</b> 파일을 선택해 무선 업데이트합니다.</p>
    <form method="POST" action="/ota" enctype="multipart/form-data">
      <input type="file" name="update" accept=".bin" required>
      <button class="act red" style="margin-top:10px" type="submit">무선 업데이트 시작</button>
    </form>
  </div>
  <form action="/reboot" method="POST" style="margin-top:10px;">
    <button class="act gray" type="submit">키링 모드로 돌아가기 (재부팅)</button>
  </form>
<script>
  function openTab(idx, btn) {
    document.querySelectorAll('.tab').forEach(b => b.classList.remove('on'));
    document.querySelectorAll('.panel').forEach(p => p.classList.remove('on'));
    btn.classList.add('on');
    document.getElementById('p' + idx).classList.add('on');
  }
  function fillNowTime() {
    const d = new Date();
    document.getElementById('nowtime').value =
      d.getFullYear()+','+(d.getMonth()+1)+','+d.getDate()+','+d.getHours()+','+d.getMinutes()+','+d.getSeconds();
  }
  function refreshState() {
    fetch('/state').then(r => r.json()).then(d => {
      document.getElementById('selColor').value = d.color;
      document.getElementById('selSound').value = d.sound;
      document.getElementById('inDday').value = d.dday;
      document.getElementById('inDlabel').value = d.dlabel;
      document.getElementById('inGoal').value = d.goal;
      const sel = document.getElementById('photoSlot');
      const prev = sel.value || '0';
      sel.innerHTML = '';
      for (let i = 0; i < 12; i++) {
        const opt = document.createElement('option');
        opt.value = i;
        opt.textContent = `슬롯 #${i+1} ${d.photos[i] ? '(📸 저장됨)' : '(비어있음)'}`;
        sel.appendChild(opt);
      }
      sel.value = prev;
      const vsel = document.getElementById('vidSlot');
      const vprev = vsel.value || '0';
      vsel.innerHTML = '';
      for (let i = 0; i < 2; i++) {
        const opt = document.createElement('option');
        opt.value = i;
        opt.textContent = `영상 슬롯 #${i+1} ${(d.videos && d.videos[i]) ? '(🎬 저장됨)' : '(비어있음)'}`;
        vsel.appendChild(opt);
      }
      vsel.value = vprev;
    }).catch(() => {});
  }
  refreshState();

  const pCan = document.getElementById('photoPrev');
  const pCtx = pCan.getContext('2d');
  let photoReady = false;
  pCtx.fillStyle = '#000'; pCtx.fillRect(0, 0, 240, 280);
  function previewPhoto(input) {
    const file = input.files[0];
    if (!file) return;
    const img = new Image();
    img.onload = () => {
      const scale = Math.max(240 / img.width, 280 / img.height);
      const w = img.width * scale, h = img.height * scale;
      pCtx.fillStyle = '#000'; pCtx.fillRect(0, 0, 240, 280);
      pCtx.drawImage(img, (240 - w) / 2, (280 - h) / 2, w, h);
      photoReady = true;
      document.getElementById('photoMsg').textContent = '미리보기 준비 완료! [키링에 올리기]를 누르세요.';
    };
    img.src = URL.createObjectURL(file);
  }
  function uploadPhoto() {
    if (!photoReady) { document.getElementById('photoMsg').textContent = '먼저 사진을 선택해 주세요!'; return; }
    const slot = document.getElementById('photoSlot').value;
    const imgData = pCtx.getImageData(0, 0, 240, 280).data;
    const rgb565 = new Uint16Array(240 * 280);
    for (let i = 0, j = 0; i < rgb565.length; i++, j += 4) {
      rgb565[i] = ((imgData[j] & 0xF8) << 8) | ((imgData[j+1] & 0xFC) << 3) | (imgData[j+2] >> 3);
    }
    const fd = new FormData();
    fd.append('photo', new Blob([rgb565.buffer], { type: 'application/octet-stream' }), 'photo.raw');
    document.getElementById('photoMsg').textContent = '키링으로 사진 전송 중...';
    fetch('/upload_photo?slot=' + slot, { method: 'POST', body: fd })
      .then(r => r.text())
      .then(t => {
        document.getElementById('photoMsg').textContent = (t === 'ok') ? `✅ 슬롯 #${Number(slot)+1} 업로드 완료!` : '업로드 실패';
        refreshState();
      }).catch(() => { document.getElementById('photoMsg').textContent = '전송 오류'; });
  }
  function deletePhoto() {
    const slot = document.getElementById('photoSlot').value;
    fetch('/del_photo?slot=' + slot, { method: 'POST' })
      .then(() => { document.getElementById('photoMsg').textContent = `🗑️ 슬롯 #${Number(slot)+1} 삭제 완료`; refreshState(); });
  }

  // 🎬 동영상 -> RPV1 (120x140 RGB565) 변환 & 업로드
  const vEl = document.getElementById('vidSrc');
  const vCan = document.getElementById('vidPrev');
  const vCtx = vCan.getContext('2d', { willReadFrequently: true });
  let vidReady = false, vidBusy = false;
  vCtx.fillStyle = '#000'; vCtx.fillRect(0, 0, 120, 140);

  function drawVideoFrameToCanvas() {
    const vw = vEl.videoWidth || 120, vh = vEl.videoHeight || 140;
    const scale = Math.max(120 / vw, 140 / vh);
    const dw = vw * scale, dh = vh * scale;
    vCtx.fillStyle = '#000';
    vCtx.fillRect(0, 0, 120, 140);
    vCtx.drawImage(vEl, (120 - dw) / 2, (140 - dh) / 2, dw, dh);
  }
  function seekVideo(sec) {
    return new Promise((resolve) => {
      const onSeeked = () => { vEl.removeEventListener('seeked', onSeeked); resolve(); };
      vEl.addEventListener('seeked', onSeeked);
      vEl.currentTime = Math.min(sec, Math.max(0, (vEl.duration || 0.1) - 0.02));
    });
  }
  function loadVideoFile(input) {
    const file = input.files[0];
    if (!file) return;
    vidReady = false;
    vEl.src = URL.createObjectURL(file);
    vEl.onloadeddata = async () => {
      await seekVideo(0.05);
      drawVideoFrameToCanvas();
      vidReady = true;
      const dur = (vEl.duration || 0).toFixed(1);
      document.getElementById('vidMsg').textContent = `준비 완료 (${dur}초 영상) · [변환 & 키링 업로드]를 누르세요!`;
    };
  }
  async function convertAndUploadVideo() {
    if (vidBusy) return;
    if (!vidReady) { document.getElementById('vidMsg').textContent = '먼저 동영상을 선택해 주세요!'; return; }
    vidBusy = true;
    const btn = document.getElementById('btnVidUpload');
    const barWrap = document.getElementById('vidBarWrap');
    const barFill = document.getElementById('vidBarFill');
    const msgEl = document.getElementById('vidMsg');
    btn.disabled = true;
    barWrap.style.display = 'block';
    barFill.style.width = '5%';

    try {
      const [maxSec, fps] = document.getElementById('vidQuality').value.split(',').map(Number);
      const useDur = Math.min(vEl.duration || 1, maxSec);
      const count = Math.max(1, Math.min(95, Math.floor(useDur * fps)));
      const frameBytes = 120 * 140 * 2;
      const outBuf = new ArrayBuffer(16 + count * frameBytes);
      const hdr = new DataView(outBuf, 0, 16);
      hdr.setUint8(0, 82); hdr.setUint8(1, 80); hdr.setUint8(2, 86); hdr.setUint8(3, 49); // "RPV1"
      hdr.setUint16(4, 120, true);
      hdr.setUint16(6, 140, true);
      hdr.setUint16(8, count, true);
      hdr.setUint16(10, fps, true);

      const pixAll = new Uint16Array(outBuf, 16);
      for (let f = 0; f < count; f++) {
        await seekVideo(f / fps);
        drawVideoFrameToCanvas();
        const rgba = vCtx.getImageData(0, 0, 120, 140).data;
        const base = f * 120 * 140;
        for (let i = 0, j = 0; i < 120 * 140; i++, j += 4) {
          pixAll[base + i] = ((rgba[j] & 0xF8) << 8) | ((rgba[j+1] & 0xFC) << 3) | (rgba[j+2] >> 3);
        }
        const pct = Math.round(((f + 1) / count) * 75);
        barFill.style.width = pct + '%';
        msgEl.textContent = `프레임 변환 중... (${f + 1}/${count})`;
      }

      const slot = document.getElementById('vidSlot').value;
      msgEl.textContent = `키링으로 업로드 중 (${(outBuf.byteLength / 1048576).toFixed(2)}MB)...`;
      barFill.style.width = '88%';
      const fd = new FormData();
      fd.append('video', new Blob([outBuf], { type: 'application/octet-stream' }), 'clip.rpv');
      const res = await fetch('/upload_video?slot=' + slot, { method: 'POST', body: fd });
      const txt = await res.text();
      barFill.style.width = '100%';
      msgEl.textContent = (txt === 'ok')
        ? `✅ 영상 슬롯 #${Number(slot)+1} (${count}프레임) 업로드 완료! 재부팅 후 재생하세요.`
        : '업로드 실패 (저장공간 부족 또는 연결 끊김)';
      refreshState();
    } catch (_) {
      msgEl.textContent = '변환/전송 중 오류가 발생했습니다. 짧은 MP4로 다시 시도해 주세요.';
    } finally {
      vidBusy = false;
      btn.disabled = false;
    }
  }
  function deleteVideo() {
    const slot = document.getElementById('vidSlot').value;
    fetch('/del_video?slot=' + slot, { method: 'POST' })
      .then(() => { document.getElementById('vidMsg').textContent = `🗑️ 영상 슬롯 #${Number(slot)+1} 삭제 완료`; refreshState(); });
  }

  const c = document.getElementById('pad'), ctx = c.getContext('2d'), msg = document.getElementById('drawMsg');
  let curCol = '22E8FF', penR = 4, drawing = false, lx = 0, ly = 0, queue = [], sending = false;
  ctx.fillStyle = '#000'; ctx.fillRect(0, 0, 240, 280);
  document.querySelectorAll('.sw').forEach(b => { b.onclick = () => { document.querySelectorAll('.sw').forEach(x => x.classList.remove('on')); b.classList.add('on'); curCol = b.dataset.c; }; });
  document.getElementById('penR').oninput = e => { penR = parseInt(e.target.value, 10); document.getElementById('penVal').textContent = penR + 'px'; };
  function getPos(e) { const r = c.getBoundingClientRect(); return [Math.max(0,Math.min(239,Math.round((e.clientX-r.left)*240/r.width))), Math.max(0,Math.min(279,Math.round((e.clientY-r.top)*280/r.height)))]; }
  function localStroke(x0,y0,x1,y1,col,rad) { ctx.strokeStyle='#'+col; ctx.fillStyle='#'+col; ctx.lineWidth=rad*2; ctx.lineCap='round'; ctx.beginPath(); ctx.moveTo(x0,y0); ctx.lineTo(x1,y1); ctx.stroke(); ctx.beginPath(); ctx.arc(x1,y1,rad,0,Math.PI*2); ctx.fill(); }
  function enqueue(x0,y0,x1,y1) { queue.push({s:`${x0},${y0},${x1},${y1}`,c:curCol,r:penR}); flush(); }
  function flush() {
    if (sending || queue.length === 0) return;
    sending = true; const first = queue[0], batch = [];
    while (queue.length > 0 && batch.length < 24 && queue[0].c === first.c && queue[0].r === first.r) batch.push(queue.shift().s);
    fetch('/draw', { method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'}, body:'c='+first.c+'&r='+first.r+'&s='+encodeURIComponent(batch.join(';')) })
      .catch(()=>{}).finally(()=>{ sending=false; if(queue.length>0) flush(); });
  }
  c.addEventListener('pointerdown', e => { e.preventDefault(); c.setPointerCapture(e.pointerId); drawing=true; [lx,ly]=getPos(e); localStroke(lx,ly,lx,ly,curCol,penR); enqueue(lx,ly,lx,ly); });
  c.addEventListener('pointermove', e => { if(!drawing) return; e.preventDefault(); const [nx,ny]=getPos(e); if(Math.hypot(nx-lx,ny-ly)<2) return; localStroke(lx,ly,nx,ny,curCol,penR); enqueue(lx,ly,nx,ny); lx=nx; ly=ny; });
  c.addEventListener('pointerup', () => drawing=false);
  c.addEventListener('pointercancel', () => drawing=false);
  function clearPad() { queue=[]; ctx.fillStyle='#000'; ctx.fillRect(0,0,240,280); fetch('/clear',{method:'POST'}).then(()=>msg.textContent='지웠습니다!'); }
  function savePad() { fetch('/save_draw',{method:'POST'}).then(r=>r.text()).then(t=>msg.textContent=t==='saved'?'✅ 저장 완료!':'실패'); }
</script>
</body>
</html>
)rawliteral";

void enterWifiSetupMode() {
  setCpuFrequencyMhz(240);
  appMode = MODE_WIFI_SETUP;
  markActivity();
  memoEditMode = false;
  wifiLiveDrawActive = false;
  shutterCounting = false;
  sfxSwipe();

  BLEDevice::deinit(false);
  delay(150);
  WiFi.mode(WIFI_AP);
  WiFi.softAP("RoboPet-Setup", "12345678");

  server.on("/", HTTP_GET, []() { server.send_P(200, "text/html", WIFI_HTML); });
  server.on("/state", HTTP_GET, []() {
    char dStr[16];
    snprintf(dStr, sizeof(dStr), "%04d-%02d-%02d", ddayYear, ddayMonth, ddayDay);
    String safeLbl = ddayLabel; safeLbl.replace("\"", "");
    String pArr = "[";
    for (int i = 0; i < MAX_PHOTOS; i++) { pArr += (photoExists[i] ? "1" : "0"); if (i < MAX_PHOTOS - 1) pArr += ","; }
    pArr += "]";
    String vArr = "[";
    for (int i = 0; i < VF_MAX_SLOTS; i++) { vArr += (vfExists[i] ? "1" : "0"); if (i < VF_MAX_SLOTS - 1) vArr += ","; }
    vArr += "]";
    String json = "{\"color\":" + String(eyeColorIdx) + ",\"sound\":" + String(soundOn ? 1 : 0) +
                  ",\"dday\":\"" + String(dStr) + "\",\"dlabel\":\"" + safeLbl +
                  "\",\"goal\":" + String(stepGoal) + ",\"photos\":" + pArr + ",\"videos\":" + vArr + "}";
    server.send(200, "application/json", json);
  });
  server.on("/upload_video", HTTP_POST, []() {
    vfScanSlots();
    int slot = constrain((int)server.arg("slot").toInt(), 0, VF_MAX_SLOTS - 1);
    if (vfLoadSlot(slot)) {
      sfxHappy();
      server.send(200, "text/plain", "ok");
    } else {
      server.send(500, "text/plain", "err");
    }
  }, []() {
    HTTPUpload& up = server.upload();
    int slot = constrain((int)server.arg("slot").toInt(), 0, VF_MAX_SLOTS - 1);
    char path[24];
    snprintf(path, sizeof(path), "/video_%d.rpv", slot);
    if (up.status == UPLOAD_FILE_START) {
      vfFreeBuffer();
      if (fsReady) uploadVideoFile = FFat.open(path, FILE_WRITE);
    } else if (up.status == UPLOAD_FILE_WRITE) {
      if (uploadVideoFile) uploadVideoFile.write(up.buf, up.currentSize);
    } else if (up.status == UPLOAD_FILE_END) {
      if (uploadVideoFile) uploadVideoFile.close();
    }
  });
  server.on("/del_video", HTTP_POST, []() {
    int slot = constrain((int)server.arg("slot").toInt(), 0, VF_MAX_SLOTS - 1);
    char path[24];
    snprintf(path, sizeof(path), "/video_%d.rpv", slot);
    if (fsReady && FFat.exists(path)) FFat.remove(path);
    vfScanSlots();
    sfxClick();
    server.send(200, "text/plain", "ok");
  });
  server.on("/upload_photo", HTTP_POST, []() {
    scanPhotos();
    int slot = constrain((int)server.arg("slot").toInt(), 0, MAX_PHOTOS - 1);
    if (loadPhotoSlot(slot)) {
      wifiLiveDrawActive = true;
      photoBuf.pushSprite(0, 0);
      sfxHappy();
      server.send(200, "text/plain", "ok");
    } else {
      server.send(500, "text/plain", "err");
    }
  }, []() {
    HTTPUpload& up = server.upload();
    int slot = constrain((int)server.arg("slot").toInt(), 0, MAX_PHOTOS - 1);
    char path[24];
    snprintf(path, sizeof(path), "/photo_%d.raw", slot);
    if (up.status == UPLOAD_FILE_START) {
      if (fsReady) uploadPhotoFile = FFat.open(path, FILE_WRITE);
    } else if (up.status == UPLOAD_FILE_WRITE) {
      if (uploadPhotoFile) uploadPhotoFile.write(up.buf, up.currentSize);
    } else if (up.status == UPLOAD_FILE_END) {
      if (uploadPhotoFile) uploadPhotoFile.close();
    }
  });
  server.on("/del_photo", HTTP_POST, []() {
    int slot = constrain((int)server.arg("slot").toInt(), 0, MAX_PHOTOS - 1);
    char path[24];
    snprintf(path, sizeof(path), "/photo_%d.raw", slot);
    if (fsReady && FFat.exists(path)) FFat.remove(path);
    scanPhotos();
    sfxClick();
    server.send(200, "text/plain", "ok");
  });
  server.on("/draw", HTTP_POST, []() {
    uint32_t col = (uint32_t)strtoul(server.arg("c").c_str(), nullptr, 16);
    int r = constrain((int)server.arg("r").toInt(), 1, 12);
    String segs = server.arg("s");
    int pos = 0;
    while (pos < (int)segs.length()) {
      int semi = segs.indexOf(';', pos);
      if (semi < 0) semi = segs.length();
      String seg = segs.substring(pos, semi); pos = semi + 1;
      int c1 = seg.indexOf(','), c2 = seg.indexOf(',', c1 + 1), c3 = seg.indexOf(',', c2 + 1);
      if (c1 > 0 && c2 > c1 && c3 > c2) {
        drawBrushLine(constrain((int)seg.substring(0, c1).toInt(), 0, 239),
                      constrain((int)seg.substring(c1 + 1, c2).toInt(), 0, 279),
                      constrain((int)seg.substring(c2 + 1, c3).toInt(), 0, 239),
                      constrain((int)seg.substring(c3 + 1).toInt(), 0, 279), r, col);
      }
    }
    hasDrawing = true; wifiLiveDrawActive = true;
    drawBuf.pushSprite(0, 0);
    server.send(200, "text/plain", "ok");
  });
  server.on("/clear", HTTP_POST, []() {
    drawBuf.fillScreen(TFT_BLACK); wifiLiveDrawActive = true;
    drawBuf.pushSprite(0, 0); sfxClick(); server.send(200, "text/plain", "ok");
  });
  server.on("/save_draw", HTTP_POST, []() {
    bool ok = saveDrawing(); if (ok) sfxHappy();
    server.send(200, "text/plain", ok ? "saved" : "err");
  });
  server.on("/save", HTTP_POST, []() {
    if (server.hasArg("color")) eyeColorIdx = (uint8_t)constrain((int)server.arg("color").toInt(), 0, 5);
    if (server.hasArg("sound")) soundOn = (server.arg("sound") == "1");
    if (server.hasArg("dday")) {
      int y=0, m=0, d=0;
      if (sscanf(server.arg("dday").c_str(), "%d-%d-%d", &y, &m, &d) == 3) {
        ddayYear = constrain(y, 1990, 2099); ddayMonth = constrain(m, 1, 12); ddayDay = constrain(d, 1, 31);
      }
    }
    if (server.hasArg("dlabel")) { String l = server.arg("dlabel"); l.trim(); if (l.length() > 0) ddayLabel = l; }
    if (server.hasArg("goal")) { uint32_t g = (uint32_t)server.arg("goal").toInt(); if (g >= 500 && g <= 50000) stepGoal = g; }
    if (server.hasArg("nowtime")) {
      int y=0, m=0, d=0, hh=0, mm=0, ss=0;
      if (sscanf(server.arg("nowtime").c_str(), "%d,%d,%d,%d,%d,%d", &y, &m, &d, &hh, &mm, &ss) == 6)
        setSystemAndRtcTime(y, m, d, hh, mm, ss);
    }
    prefs.putUChar("color", eyeColorIdx); prefs.putBool("sound", soundOn);
    prefs.putInt("dd_y", ddayYear); prefs.putInt("dd_m", ddayMonth); prefs.putInt("dd_d", ddayDay);
    prefs.putString("dd_lbl", ddayLabel); prefs.putUInt("st_goal", stepGoal);
    server.send(200, "text/html; charset=utf-8", "<h2>저장 완료! 키링이 재부팅됩니다...</h2>");
    delay(600); ESP.restart();
  });
  server.on("/reboot", HTTP_POST, []() {
    server.send(200, "text/html; charset=utf-8", "<h2>재부팅 중...</h2>");
    delay(400); ESP.restart();
  });
  server.on("/ota", HTTP_POST, []() {
    server.send(200, "text/html; charset=utf-8", Update.hasError() ? "<h2>실패</h2>" : "<h2>업데이트 성공! 재부팅 중...</h2>");
    delay(600); ESP.restart();
  }, []() {
    HTTPUpload& up = server.upload();
    if (up.status == UPLOAD_FILE_START) Update.begin(UPDATE_SIZE_UNKNOWN);
    else if (up.status == UPLOAD_FILE_WRITE) Update.write(up.buf, up.currentSize);
    else if (up.status == UPLOAD_FILE_END) Update.end(true);
  });

  server.begin();
}

// ============================================================
// 12. 터치 제스처 (앱 서랍 + 20개 앱) & 측면 PWR 버튼
// ============================================================
bool touching = false;
int startX = 0, startY = 0, lastX = 0, lastY = 0;
float rubDist = 0;
bool rubDone = false;

void openApp(AppMode m) {
  appMode = m;
  memoEditMode = false;
  shutterCounting = false;
  if (m == MODE_MEMO)  memoHintUntilMs = millis() + 3500;
  if (m == MODE_FLASH) flashHintUntilMs = millis() + 2800;
  if (m == MODE_PHOTO) photoHudUntilMs = millis() + 3000;
  if (m == MODE_GAME)  mgOpenHub();
  if (m == MODE_NAV)   sendBleDrawMsg("REQ:V");
  if (m == MODE_VIDEO) { vfHudUntilMs = millis() + 2600; if (vfPsramBuf == nullptr) vfScanSlots(); }
  applyCurrentBrightness();
  sfxClick();
}

void handleTouch() {
  int tx = 0, ty = 0;
  bool nowTouch = readTouch(tx, ty);

  if (nowTouch) {
    bool wasOff = !screenAwake;
    markActivity();
    if (wasOff) { sfxBoot(); return; }
  }

  // 원격 분실 사이렌 & 타이머 알람 & VIP 알림 팝업 우선 해제
  if (lwHandleAlarmTouch(nowTouch)) return;
  if (scHandleOverlayTouch(nowTouch)) return;

  // 커플 알림 팝업이 떠 있을 때 터치하면 닫기
  if (couplePopupIdx >= 0 && millis() < couplePopupUntilMs) {
    if (nowTouch && !touching) {
      touching = true;
      couplePopupUntilMs = 0; couplePopupIdx = -1;
      sfxClick();
    } else if (!nowTouch) touching = false;
    return;
  }

  // 전용 모듈 터치 위임
  if (appMode == MODE_GAME)  { mgHandleTouch(nowTouch, tx, ty); return; }
  if (appMode == MODE_CAT)   { wcHandleTouch(nowTouch, tx, ty); return; }
  if (appMode == MODE_CLOCK) { scHandleClockTouch(nowTouch, tx, ty); return; }
  if (appMode == MODE_TODO)  { scHandleTodoTouch(nowTouch, tx, ty); return; }
  if (appMode == MODE_AQUARIUM || appMode == MODE_NAV) {
    naHandleTouch(nowTouch, tx, ty);
    return;
  }
  if (appMode == MODE_VIDEO) {
    vfHandleTouch(nowTouch, tx, ty);
    return;
  }
  if (appMode == MODE_WEATHER || appMode == MODE_BUS || appMode == MODE_FINDER) {
    lwHandleTouch(nowTouch, tx, ty);
    return;
  }

  // 메모장 직접 그리기 모드
  if (appMode == MODE_MEMO && memoEditMode) {
    if (nowTouch && !touching) {
      touching = true; startX = lastX = tx; startY = lastY = ty;
      if (ty < 236) {
        int rad = (memoPenIdx == 6) ? 7 : 3;
        drawBrushLine(tx, ty, tx, ty, rad, PEN_COLORS[memoPenIdx]);
        hasDrawing = true;
        char pkt[48]; snprintf(pkt, sizeof(pkt), "D:%s,%d,%d,%d,%d,%d", PEN_HEX[memoPenIdx], rad, tx, ty, tx, ty);
        sendBleDrawMsg(pkt);
      }
    } else if (nowTouch && touching) {
      if (ty < 236 && lastY < 236 && hypotf(tx - lastX, ty - lastY) >= 2.0f) {
        int rad = (memoPenIdx == 6) ? 7 : 3;
        drawBrushLine(lastX, lastY, tx, ty, rad, PEN_COLORS[memoPenIdx]);
        hasDrawing = true;
        char pkt[48]; snprintf(pkt, sizeof(pkt), "D:%s,%d,%d,%d,%d,%d", PEN_HEX[memoPenIdx], rad, lastX, lastY, tx, ty);
        sendBleDrawMsg(pkt);
      }
      lastX = tx; lastY = ty;
    } else if (!nowTouch && touching) {
      touching = false;
      if (startY >= 236 && lastY >= 236) {
        if (lastX < 90) { memoPenIdx = (memoPenIdx + 1) % 7; sfxClick(); }
        else if (lastX < 152) { drawBuf.fillScreen(TFT_BLACK); hasDrawing = false; sendBleDrawMsg("C"); sfxClick(); }
        else { saveDrawing(); sendBleDrawMsg("S"); memoEditMode = false; sfxHappy(); }
      }
    }
    return;
  }

  // 일반 터치 처리
  if (nowTouch && !touching) {
    touching = true; startX = lastX = tx; startY = lastY = ty; rubDist = 0; rubDone = false;
  } else if (nowTouch && touching) {
    int dx = tx - lastX, dy = ty - lastY;
    lastX = tx; lastY = ty;
    if (appMode == MODE_PET) {
      targetX = constrain((tx - 120) * 0.22f, -22.0f, 22.0f);
      targetY = constrain((ty - 140) * 0.18f, -16.0f, 16.0f);
      rubDist += hypotf(dx, dy);
      if (rubDist > 90 && !rubDone && abs(tx - startX) < 75) { rubDone = true; setMood(MOOD_HAPPY, 2500); }
    }
  } else if (!nowTouch && touching) {
    touching = false;
    int totalDx = lastX - startX, totalDy = lastY - startY;
    bool isTap = (hypotf(totalDx, totalDy) < 24 && !rubDone);

    // 0) 앱 서랍 (Launcher, 4페이지 20개 앱)
    if (appMode == MODE_LAUNCHER) {
      if (abs(totalDx) > 50 && abs(totalDx) > abs(totalDy)) {
        launcherPage = (launcherPage + (totalDx < 0 ? 1 : LAUNCHER_PAGES - 1)) % LAUNCHER_PAGES;
        sfxSwipe();
        return;
      }
      if (isTap) {
        if (lastY < 32) {
          if (millis() - lastTopTapMs < 900) topTapCount++; else topTapCount = 1;
          lastTopTapMs = millis();
          if (topTapCount >= 3) { topTapCount = 0; enterWifiSetupMode(); return; }
        }
        if (lastX >= 16 && lastX <= 224 && lastY >= 38 && lastY <= 254) {
          int col = (lastX >= 120) ? 1 : 0;
          int row = constrain((lastY - 38) / 74, 0, 2);
          int idx = launcherPage * 6 + row * 2 + col;
          if (idx < TOTAL_LAUNCHER_APPS) {
            if (LAUNCHER_APPS[idx].mode == MODE_WIFI_SETUP) enterWifiSetupMode();
            else openApp(LAUNCHER_APPS[idx].mode);
          }
        }
      }
      return;
    }

    // 1) 좌상단 '< 메뉴' 탭 → 앱 서랍 복귀
    if (isTap && lastX < 74 && lastY < 34 && appMode != MODE_FLASH) {
      shutterCounting = false;
      appMode = MODE_LAUNCHER;
      applyCurrentBrightness();
      sfxSwipe();
      return;
    }

    // 우상단 상태바 3연타 → Wi-Fi 설정 모드
    if (isTap && lastX >= 74 && lastY < 34 && appMode != MODE_FLASH) {
      if (millis() - lastTopTapMs < 900) topTapCount++; else topTapCount = 1;
      lastTopTapMs = millis();
      if (topTapCount >= 3) { topTapCount = 0; enterWifiSetupMode(); return; }
    }

    // 2) 스와이프 제스처 처리
    if (!isTap && !rubDone) {
      if (appMode == MODE_FLASH && (abs(totalDx) > 50 || abs(totalDy) > 50)) {
        appMode = MODE_LAUNCHER; applyCurrentBrightness(); sfxSwipe(); return;
      }
      if (appMode == MODE_PET) {
        if (totalDy < -55 && abs(totalDy) > abs(totalDx)) { appMode = MODE_LAUNCHER; sfxSwipe(); return; }
        if (abs(totalDx) > 55 && abs(totalDx) > abs(totalDy)) {
          appMode = MODE_CLOCK; sfxSwipe(); return;
        }
      }
      if (appMode == MODE_MUSIC && abs(totalDy) > 45 && abs(totalDy) > abs(totalDx) * 1.2f) {
        isMuted = false;
        if (totalDy < 0) { btnFlash[5] = 8; sfxVolUp(); sendMediaKey(0x10); }
        else { btnFlash[3] = 8; sfxVolDown(); sendMediaKey(0x20); }
        return;
      }
      if (appMode == MODE_SHORTS && abs(totalDy) > 45 && abs(totalDy) > abs(totalDx) * 1.2f) {
        bool nextVid = (totalDy < 0);
        shortsFlashBtn = nextVid ? 3 : 0; shortsFlashFrames = 8;
        sfxSwipe(); sendShortsNav(nextVid);
        return;
      }
      if (appMode == MODE_PHOTO && abs(totalDx) > 45 && abs(totalDx) > abs(totalDy)) {
        stepPhoto(totalDx < 0 ? 1 : -1); photoHudUntilMs = millis() + 2200; sfxSwipe(); return;
      }
      return;
    }

    // 3) 각 앱별 탭(클릭) 처리
    if (!isTap) return;

    if (appMode == MODE_PET) {
      if (rsHandlePetTap(lastX, lastY)) return;
      if (millis() - lastPokeMs < 2000) pokeCount++; else pokeCount = 1;
      lastPokeMs = millis();
      if (pokeCount >= 3) { pokeCount = 0; setMood(MOOD_GRUMPY, 2400); }
      else setMood(MOOD_SURPRISED, 1100);
    } else if (appMode == MODE_PHOTO) {
      if (photoCount == 0) {
        if (lastY > 175 && lastY < 225) enterWifiSetupMode();
      } else if (lastX < 70) {
        stepPhoto(-1); photoHudUntilMs = millis() + 2200; sfxClick();
      } else if (lastX > 170) {
        stepPhoto(1); photoHudUntilMs = millis() + 2200; sfxClick();
      } else {
        photoSlideshow = !photoSlideshow;
        lastSlideMs = millis();
        photoHudUntilMs = millis() + 2600;
        sfxClick();
      }
    } else if (appMode == MODE_COUPLE_MSG) {
      if (lastX >= 16 && lastX <= 224 && lastY >= 44 && lastY <= 254) {
        int col = (lastX >= 120) ? 1 : 0;
        int row = constrain((lastY - 44) / 70, 0, 2);
        int idx = row * 2 + col;
        char pkt[16]; snprintf(pkt, sizeof(pkt), "Q:%d", idx);
        sendBleDrawMsg(pkt);
        coupleSentIdx = idx;
        coupleSentUntilMs = millis() + 1800;
        sfxHappy();
      }
    } else if (appMode == MODE_SHUTTER) {
      if (lastY >= 42 && lastY <= 78) {
        shutterDelayIdx = constrain((lastX - 16) / 52, 0, 3);
        shutterCounting = false;
        sfxClick();
      } else if (lastY >= 96 && lastY <= 216 && lastX >= 60 && lastX <= 180) {
        if (shutterCounting) {
          shutterCounting = false; sfxClick();
        } else {
          int d = SHUTTER_DELAYS[shutterDelayIdx];
          if (d == 0) {
            shutterFlashUntilMs = millis() + 200;
            sfxShutter();
            sendMediaKey(0x10);
          } else {
            shutterCounting = true;
            shutterRemainSec = d;
            shutterNextTickMs = millis() + 1000;
            queueNote(880, 65);
          }
        }
      }
    } else if (appMode == MODE_SHORTS) {
      if (lastY >= 38 && lastY <= 66) {
        shortsDragMode = !shortsDragMode; sfxClick();
      } else if (lastY >= 72 && lastY <= 122) {
        shortsFlashBtn = 0; shortsFlashFrames = 8; sfxClick(); sendShortsNav(false);
      } else if (lastY >= 128 && lastY <= 176) {
        if (lastX < 120) { shortsFlashBtn = 1; shortsFlashFrames = 8; sfxHappy(); sendShortsLike(); }
        else { shortsFlashBtn = 2; shortsFlashFrames = 8; sfxClick(); sendMediaKey(0x01); }
      } else if (lastY >= 182 && lastY <= 232) {
        shortsFlashBtn = 3; shortsFlashFrames = 8; sfxClick(); sendShortsNav(true);
      } else if (lastY >= 238) {
        if (lastX < 120) { sfxVolDown(); sendMediaKey(0x20); }
        else { sfxVolUp(); sendMediaKey(0x10); }
      }
    } else if (appMode == MODE_STEP) {
      if (lastY >= 218 && lastY <= 258 && lastX >= 60 && lastX <= 180) {
        if (millis() < stepResetConfirmMs) { stepCount = 0; prefs.putUInt("steps", 0); stepResetConfirmMs = 0; sfxHappy(); }
        else { stepResetConfirmMs = millis() + 3000; sfxClick(); }
      }
    } else if (appMode == MODE_MUSIC) {
      if (lastY >= 152 && lastY <= 205) {
        if (lastX < 88) { btnFlash[0] = 8; sfxClick(); sendMediaKey(0x04); }
        else if (lastX > 152) { btnFlash[2] = 8; sfxClick(); sendMediaKey(0x02); }
        else { btnFlash[1] = 8; isPlaying = !isPlaying; sfxClick(); sendMediaKey(0x01); }
      } else if (lastY >= 208 && lastY <= 256) {
        if (lastX < 100) { isMuted = false; btnFlash[3] = 8; sfxVolDown(); sendMediaKey(0x20); }
        else if (lastX > 140) { isMuted = false; btnFlash[5] = 8; sfxVolUp(); sendMediaKey(0x10); }
        else { isMuted = !isMuted; btnFlash[4] = 8; sfxClick(); sendMediaKey(0x08); }
      }
    } else if (appMode == MODE_MEMO) {
      if (millis() < memoHintUntilMs && lastY >= 216 && lastY <= 260) { memoEditMode = true; sfxClick(); }
      else { memoHintUntilMs = millis() + 4000; sfxClick(); }
    } else if (appMode == MODE_CALC) {
      if (lastX >= 14 && lastX <= 226 && lastY >= 88 && lastY <= 258) {
        pressCalcKey(constrain((lastY - 90) / 34, 0, 4) * 4 + constrain((lastX - 16) / 53, 0, 3));
      }
    } else if (appMode == MODE_FLASH) {
      flashSubMode = (flashSubMode + 1) % 4; flashHintUntilMs = millis() + 2400; sfxClick();
    }
  }
}

void handlePowerButton() {
  static bool wasPressed = false;
  static unsigned long pressStart = 0, lastClickMs = 0;
  static int clickCount = 0;
  bool pressed = (digitalRead(PIN_SYS_OUT) == LOW);

  if (pressed && !wasPressed) { wasPressed = true; pressStart = millis(); }
  else if (pressed && wasPressed) {
    if (millis() - pressStart > 3000) {
      prefs.putUInt("steps", stepCount);
      tft.setBrightness(BRIGHT_ACTIVE);
      canvas.fillScreen(TFT_BLACK);
      canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(MC_DATUM);
      canvas.setTextColor(0xFB7185U); canvas.drawString("안녕히 계세요!", 120, 140);
      canvas.pushSprite(0, 0);
      sfxGrumpy(); delay(600);
      tft.setBrightness(0); digitalWrite(PIN_SYS_EN, LOW);
      while (true) delay(100);
    }
  } else if (!pressed && wasPressed) {
    wasPressed = false;
    if (millis() - pressStart < 600) { clickCount++; lastClickMs = millis(); }
  }

  if (clickCount > 0 && millis() - lastClickMs > 420) {
    if (clickCount >= 2) {
      if (appMode == MODE_WIFI_SETUP) ESP.restart();
      else enterWifiSetupMode();
    } else {
      if (screenAwake) { screenAwake = false; isDimmed = false; applyCurrentBrightness(); }
      else { markActivity(); sfxClick(); }
    }
    clickCount = 0;
  }
}

// ============================================================
// 13. 화면 렌더링 (앱 서랍 + 20개 앱 + 오버레이)
// ============================================================
void drawStatusBar(bool showBackBtn) {
  if (showBackBtn) {
    canvas.fillRoundRect(24, 7, 48, 20, 10, 0x1E293BU);
    canvas.setFont(&lgfx::fonts::efontKR_12);
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(0xE2E8F0U);
    canvas.drawString("<메뉴", 48, 17);
  } else {
    canvas.setFont(&lgfx::fonts::Font0);
    canvas.setTextDatum(TL_DATUM);
    canvas.setTextColor(bleConnected ? 0x38BDF8U : 0x64748BU);
    canvas.drawString(bleConnected ? "BLE OK" : "BLE", 36, 12);
  }

  struct tm t;
  if (getNowTm(t) && appMode != MODE_CLOCK) {
    char hm[8]; snprintf(hm, sizeof(hm), "%02d:%02d", t.tm_hour, t.tm_min);
    canvas.setFont(&lgfx::fonts::Font0);
    canvas.setTextDatum(TC_DATUM);
    canvas.setTextColor(0x94A3B8U);
    canvas.drawString(hm, 124, 12);
  }

  int pct = readBatteryPercent();
  canvas.drawRoundRect(178, 11, 22, 11, 2, 0x94A3B8U);
  canvas.fillRect(200, 14, 2, 5, 0x94A3B8U);
  canvas.fillRect(180, 13, map(pct, 0, 100, 2, 18), 7, pct > 20 ? 0x4ADE80U : 0xF43F5EU);
}

void drawAppIcon(int cx, int cy, uint8_t id, uint32_t col) {
  switch (id) {
    case 0:
      canvas.fillRoundRect(cx - 14, cy - 6, 11, 11, 3, col);
      canvas.fillRoundRect(cx + 3, cy - 6, 11, 11, 3, col);
      break;
    case 1:
      canvas.drawCircle(cx, cy, 11, col);
      canvas.drawLine(cx, cy, cx, cy - 6, col);
      canvas.drawLine(cx, cy, cx + 5, cy, col);
      break;
    case 2:
      canvas.drawRoundRect(cx - 12, cy - 9, 24, 18, 3, col);
      canvas.fillCircle(cx - 5, cy - 3, 2, col);
      canvas.fillTriangle(cx - 9, cy + 7, cx, cy - 1, cx + 9, cy + 7, col);
      break;
    case 3:
      canvas.fillCircle(cx - 5, cy - 2, 6, col);
      canvas.fillCircle(cx + 5, cy - 2, 6, col);
      canvas.fillTriangle(cx - 11, cy, cx + 11, cy, cx, cy + 11, col);
      break;
    case 4:
      canvas.drawLine(cx - 9, cy + 9, cx + 8, cy - 8, col);
      canvas.drawLine(cx - 8, cy + 10, cx + 9, cy - 7, col);
      canvas.fillCircle(cx + 8, cy - 8, 3, col);
      break;
    case 5:
      canvas.fillCircle(cx - 5, cy + 6, 4, col);
      canvas.fillCircle(cx + 6, cy + 4, 4, col);
      canvas.drawFastVLine(cx - 1, cy - 8, 14, col);
      canvas.drawFastVLine(cx + 10, cy - 10, 14, col);
      canvas.drawLine(cx - 1, cy - 8, cx + 10, cy - 10, col);
      break;
    case 6:
      canvas.drawRoundRect(cx - 12, cy - 7, 24, 16, 4, col);
      canvas.fillRect(cx - 5, cy - 10, 10, 3, col);
      canvas.drawCircle(cx, cy + 1, 5, col);
      break;
    case 7:
      canvas.drawRoundRect(cx - 10, cy - 11, 20, 22, 5, col);
      canvas.fillTriangle(cx - 3, cy - 5, cx + 6, cy, cx - 3, cy + 5, col);
      break;
    case 8:
      canvas.fillEllipse(cx - 5, cy - 2, 4, 7, col);
      canvas.fillEllipse(cx + 5, cy + 3, 4, 7, col);
      break;
    case 9:
      canvas.fillRoundRect(cx - 13, cy - 6, 26, 13, 6, col);
      canvas.fillCircle(cx - 6, cy, 2, TFT_BLACK);
      canvas.fillCircle(cx + 6, cy, 2, TFT_BLACK);
      break;
    case 10:
      canvas.drawRoundRect(cx - 10, cy - 10, 20, 20, 3, col);
      canvas.fillRect(cx - 7, cy - 7, 14, 4, col);
      canvas.fillCircle(cx - 4, cy + 3, 2, col);
      canvas.fillCircle(cx + 4, cy + 3, 2, col);
      break;
    case 11:
      canvas.fillCircle(cx, cy - 3, 7, col);
      canvas.fillRect(cx - 4, cy + 5, 8, 5, col);
      break;
    case 16:
      wcDrawAppIcon(cx, cy, col);
      break;
    case 17:
      scDrawTodoIcon(cx, cy, col);
      break;
    case 18:
    case 19:
      naDrawAppIcon(cx, cy, id, col);
      break;
    case 20:
      vfDrawAppIcon(cx, cy, col);
      break;
    default:
      lwDrawExtraIcon(cx, cy, id, col);
      break;
  }
}

void drawLauncherScreen() {
  canvas.fillScreen(0x070B14U);
  drawStatusBar(false);

  for (int i = 0; i < 6; i++) {
    int appIdx = launcherPage * 6 + i;
    if (appIdx >= TOTAL_LAUNCHER_APPS) continue;
    const AppItem& app = LAUNCHER_APPS[appIdx];
    int col = i % 2, row = i / 2;
    int bx = 18 + col * 106;
    int by = 38 + row * 72;

    canvas.fillRoundRect(bx, by, 98, 64, 16, 0x151D2EU);
    canvas.drawRoundRect(bx, by, 98, 64, 16, 0x26334DU);
    drawAppIcon(bx + 49, by + 23, app.iconId, app.color);

    canvas.setFont(&lgfx::fonts::efontKR_12);
    canvas.setTextDatum(BC_DATUM);
    canvas.setTextColor(0xF1F5F9U);
    canvas.drawString(app.name, bx + 49, by + 58);
  }

  for (int p = 0; p < LAUNCHER_PAGES; p++) {
    canvas.fillCircle(96 + p * 16, 266, launcherPage == p ? 4 : 2, launcherPage == p ? 0x38BDF8U : 0x475569U);
  }
}

void drawPhotoScreen() {
  if (photoCount == 0) {
    canvas.fillScreen(0x0B1120U);
    canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(0xEC4899U); canvas.drawString("미니 포토 앨범", 120, 92);
    canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextColor(0x94A3B8U);
    canvas.drawString("아직 저장된 사진이 없어요!", 120, 124);
    canvas.drawString("Wi-Fi(192.168.4.1)에서 올려보세요", 120, 144);
    canvas.fillRoundRect(46, 182, 148, 36, 18, 0xDB2777U);
    canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextColor(TFT_WHITE);
    canvas.drawString("사진 올리기 열기", 120, 200);
    return;
  }
  photoBuf.pushSprite(&canvas, 0, 0);
  if (millis() < photoHudUntilMs) {
    canvas.fillRoundRect(44, 232, 152, 30, 15, 0x0F172AU);
    canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(TFT_WHITE);
    char info[32];
    snprintf(info, sizeof(info), "#%d (%d장) %s", currentPhotoSlot + 1, photoCount, photoSlideshow ? "자동▶" : "수동");
    canvas.drawString(info, 120, 247);
  }
}

void drawCoupleMsgScreen() {
  canvas.fillScreen(0x0A0E1AU);
  for (int i = 0; i < 6; i++) {
    int col = i % 2, row = i / 2;
    int bx = 18 + col * 106, by = 44 + row * 70;
    bool sent = (coupleSentIdx == i && millis() < coupleSentUntilMs);
    uint32_t bg = sent ? COUPLE_MSGS[i].color : 0x171F33U;
    canvas.fillRoundRect(bx, by, 98, 62, 15, bg);
    canvas.drawRoundRect(bx, by, 98, 62, 15, COUPLE_MSGS[i].color);

    canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(sent ? TFT_BLACK : TFT_WHITE);
    canvas.drawString(sent ? "전송됨!" : COUPLE_MSGS[i].title, bx + 49, by + 24);

    canvas.setFont(&lgfx::fonts::efontKR_12);
    canvas.setTextColor(sent ? 0x111827U : COUPLE_MSGS[i].color);
    canvas.drawString(COUPLE_MSGS[i].sub, bx + 49, by + 46);
  }
  canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextDatum(MC_DATUM);
  canvas.setTextColor(0x64748BU);
  canvas.drawString("터치하면 연인 키링에 알림 전송!", 120, 264);
}

void drawShutterScreen() {
  if (millis() < shutterFlashUntilMs) { canvas.fillScreen(TFT_WHITE); return; }
  canvas.fillScreen(0x090D18U);

  const char* lbls[4] = { "즉시", "3초", "5초", "10초" };
  for (int i = 0; i < 4; i++) {
    int bx = 18 + i * 52;
    bool on = (shutterDelayIdx == i);
    canvas.fillRoundRect(bx, 44, 48, 30, 10, on ? 0x0284C7U : 0x1E293BU);
    canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(on ? TFT_WHITE : 0x94A3B8U);
    canvas.drawString(lbls[i], bx + 24, 59);
  }

  canvas.fillCircle(120, 156, 52, shutterCounting ? 0xE11D48U : 0x1E293BU);
  canvas.drawCircle(120, 156, 52, shutterCounting ? 0xFDA4AFU : 0x38BDF8U);
  canvas.fillCircle(120, 156, 42, shutterCounting ? 0xBE123CU : 0xFFFFFFU);

  if (shutterCounting) {
    char num[8]; snprintf(num, sizeof(num), "%d", shutterRemainSec);
    canvas.setFont(&lgfx::fonts::Font6); canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(TFT_WHITE); canvas.drawString(num, 120, 158);
  } else {
    canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(0x0F172AU); canvas.drawString("촬영", 120, 156);
  }

  canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextDatum(MC_DATUM);
  canvas.setTextColor(0x94A3B8U);
  canvas.drawString(shutterCounting ? "다시 터치하면 취소" : "폰 카메라 켜고 눌러주세요!", 120, 236);
  canvas.setTextColor(bleConnected ? 0x4ADE80U : 0xFB7185U);
  canvas.drawString(bleConnected ? "BLE 셔터 준비 완료" : "블루투스를 연결해 주세요", 120, 256);
}

void drawShortsScreen() {
  canvas.fillScreen(0x090D18U);
  canvas.fillRoundRect(30, 38, 180, 26, 13, 0x1E293BU);
  canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextDatum(MC_DATUM);
  canvas.setTextColor(0xFB923CU);
  canvas.drawString(shortsDragMode ? "방식: 드래그 (아이폰/틱톡)" : "방식: 휠 (갤럭시 추천)", 120, 51);

  canvas.fillRoundRect(22, 72, 196, 48, 14, (shortsFlashBtn == 0 && shortsFlashFrames > 0) ? 0xFB923CU : 0x1E293BU);
  canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextColor(TFT_WHITE);
  canvas.drawString("▲ 이전 영상", 120, 96);

  canvas.fillRoundRect(22, 128, 94, 46, 14, (shortsFlashBtn == 1 && shortsFlashFrames > 0) ? 0xF43F5EU : 0x3F121CU);
  canvas.setTextColor(0xFDA4AFU); canvas.drawString("♥ 좋아요", 69, 151);

  canvas.fillRoundRect(124, 128, 94, 46, 14, (shortsFlashBtn == 2 && shortsFlashFrames > 0) ? 0x38BDF8U : 0x172554U);
  canvas.setTextColor(0xBAE6FDU); canvas.drawString("재생/정지", 171, 151);

  canvas.fillRoundRect(22, 182, 196, 48, 14, (shortsFlashBtn == 3 && shortsFlashFrames > 0) ? 0xFB923CU : 0x0284C7U);
  canvas.setTextColor(TFT_WHITE); canvas.drawString("▼ 다음 영상", 120, 206);

  canvas.fillRoundRect(22, 238, 94, 28, 10, 0x1E293BU);
  canvas.fillRoundRect(124, 238, 94, 28, 10, 0x1E293BU);
  canvas.setFont(&lgfx::fonts::Font2); canvas.setTextColor(0x94A3B8U);
  canvas.drawString("VOL -", 69, 252); canvas.drawString("VOL +", 171, 252);
}

void drawPedometerScreen() {
  float pct = min(1.0f, (float)stepCount / (float)max((uint32_t)1, stepGoal));
  canvas.fillArc(120, 114, 70, 58, 0, 360, 0x1E293BU);
  if (pct > 0.005f) canvas.fillArc(120, 114, 70, 58, 270, 270 + max(2, (int)(pct * 360)), pct >= 1.0f ? 0xFACC15U : 0x4ADE80U);
  canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(MC_DATUM); canvas.setTextColor(0x94A3B8U);
  canvas.drawString("오늘 걸음수", 120, 84);
  char sBuf[16]; snprintf(sBuf, sizeof(sBuf), "%lu", (unsigned long)stepCount);
  canvas.setFont(&lgfx::fonts::Font4); canvas.setTextColor(TFT_WHITE); canvas.drawString(sBuf, 120, 118);
  char gBuf[24]; snprintf(gBuf, sizeof(gBuf), "목표 %lu (%d%%)", (unsigned long)stepGoal, (int)(pct * 100));
  canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextColor(0x4ADE80U); canvas.drawString(gBuf, 120, 146);
  char kmStr[20], kcalStr[20]; snprintf(kmStr, sizeof(kmStr), "%.2f km", stepCount * 0.0007f); snprintf(kcalStr, sizeof(kcalStr), "%.0f kcal", stepCount * 0.04f);
  canvas.fillRoundRect(18, 188, 98, 30, 10, 0x151E2FU); canvas.fillRoundRect(124, 188, 98, 30, 10, 0x151E2FU);
  canvas.setFont(&lgfx::fonts::Font2); canvas.setTextColor(0x38BDF8U); canvas.drawString(kmStr, 67, 203);
  canvas.setTextColor(0xFB923CU); canvas.drawString(kcalStr, 173, 203);
  bool cf = (millis() < stepResetConfirmMs);
  canvas.fillRoundRect(64, 226, 112, 28, 14, cf ? 0xE11D48U : 0x1E293BU);
  canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextColor(TFT_WHITE);
  canvas.drawString(cf ? "한번 더 탭!" : "걸음 초기화", 120, 240);
}

void drawMusicScreen(uint32_t frame) {
  uint32_t col = EYE_COLORS[eyeColorIdx];
  int bounce = (isPlaying && !isMuted) ? (int)(fabsf(sinf(frame * 0.16f)) * 4) : 0;
  int ey = 40 - bounce, eh = (isPlaying && !isMuted) ? 18 + bounce / 2 : 12;
  canvas.fillRoundRect(78, ey, 26, eh, 7, col); canvas.fillRoundRect(136, ey, 26, eh, 7, col);
  canvas.fillArc(120, ey + 19, 7, 4, 25, 155, col);
  for (int i = 0; i < 4; i++) {
    int bh = (isPlaying && !isMuted) ? 5 + (int)(fabsf(sinf(frame * 0.14f + i * 1.1f)) * 16) : 3;
    canvas.fillRoundRect(24 + i * 7, 66 - bh, 4, bh, 2, 0xFF2A4BU);
    canvas.fillRoundRect(190 + i * 7, 66 - bh, 4, bh, 2, 0xFF2A4BU);
  }
  canvas.fillRoundRect(64, 75, 112, 20, 10, 0x3F121CU);
  canvas.fillCircle(77, 85, 5, 0xFF2A4BU); canvas.fillTriangle(75, 82, 75, 88, 80, 85, TFT_WHITE);
  canvas.setFont(&lgfx::fonts::Font0); canvas.setTextDatum(ML_DATUM); canvas.setTextColor(0xFECDD3U); canvas.drawString("YOUTUBE MUSIC", 88, 85);

  canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextColor(TFT_WHITE);
  int tw = canvas.textWidth(trackTitle);
  if (tw > 204) {
    canvas.setClipRect(18, 100, 204, 24); canvas.setTextDatum(TL_DATUM);
    int span = tw + 48, tx = 20 - ((int)marqueeX % span);
    canvas.drawString(trackTitle, tx, 104); canvas.drawString(trackTitle, tx + span, 104);
    canvas.clearClipRect();
  } else { canvas.setTextDatum(TC_DATUM); canvas.drawString(trackTitle, 120, 104); }
  canvas.setTextDatum(TC_DATUM); canvas.setTextColor(0x94A3B8U); canvas.drawString(trackArtist, 120, 128);

  int by = 178;
  canvas.fillCircle(56, by, 19, btnFlash[0] ? 0x475569U : 0x1E293BU);
  canvas.fillRect(48, by - 6, 3, 12, TFT_WHITE); canvas.fillTriangle(62, by - 6, 52, by, 62, by + 6, TFT_WHITE);
  canvas.fillCircle(120, by, 23, btnFlash[1] ? 0xFF6B81U : 0xFF2A4BU);
  if (isPlaying) { canvas.fillRoundRect(113, by - 8, 5, 16, 1, TFT_WHITE); canvas.fillRoundRect(122, by - 8, 5, 16, 1, TFT_WHITE); }
  else canvas.fillTriangle(115, by - 8, 128, by, 115, by + 8, TFT_WHITE);
  canvas.fillCircle(184, by, 19, btnFlash[2] ? 0x475569U : 0x1E293BU);
  canvas.fillRect(189, by - 6, 3, 12, TFT_WHITE); canvas.fillTriangle(178, by - 6, 188, by, 178, by + 6, TFT_WHITE);

  int vy = 214;
  canvas.fillRoundRect(26, vy, 72, 32, 12, btnFlash[3] ? 0x38BDF8U : 0x1E293BU);
  canvas.setFont(&lgfx::fonts::Font2); canvas.setTextDatum(MC_DATUM);
  canvas.setTextColor(btnFlash[3] ? TFT_BLACK : TFT_WHITE); canvas.drawString("VOL -", 62, vy + 16);
  canvas.fillRoundRect(102, vy, 36, 32, 12, btnFlash[4] ? 0x475569U : (isMuted ? 0x9F1239U : 0x1E293BU));
  canvas.fillRect(112, vy + 13, 5, 6, TFT_WHITE); canvas.fillTriangle(116, vy + 13, 123, vy + 8, 123, vy + 24, TFT_WHITE);
  if (isMuted) { canvas.drawLine(111, vy + 8, 129, vy + 24, 0xFECDD3U); }
  canvas.fillRoundRect(142, vy, 72, 32, 12, btnFlash[5] ? 0x38BDF8U : 0x1E293BU);
  canvas.setTextColor(btnFlash[5] ? TFT_BLACK : TFT_WHITE); canvas.drawString("VOL +", 178, vy + 16);
}

void drawMemoScreen() {
  drawBuf.pushSprite(&canvas, 0, 0);
  if (!hasDrawing && !memoEditMode) {
    canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(TC_DATUM);
    canvas.setTextColor(0x94A3B8U); canvas.drawString("컬러 메모장", 120, 96);
    canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextColor(0x64748BU);
    canvas.drawString("화면을 터치해 직접 그려보세요!", 120, 128);
  }
  if (memoEditMode) {
    canvas.fillRect(0, 236, 240, 44, 0x111827U); canvas.drawFastHLine(0, 236, 240, 0x334155U);
    canvas.fillCircle(60, 257, 13, PEN_COLORS[memoPenIdx]); canvas.drawCircle(60, 257, 13, TFT_WHITE);
    canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(MC_DATUM);
    canvas.fillRoundRect(92, 243, 56, 28, 8, 0x334155U); canvas.setTextColor(TFT_WHITE); canvas.drawString("지움", 120, 257);
    canvas.fillRoundRect(156, 243, 56, 28, 8, 0x16A34AU); canvas.drawString("저장", 184, 257);
  } else if (millis() < memoHintUntilMs) {
    canvas.fillRoundRect(58, 222, 124, 30, 15, 0x0284C7U);
    canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(MC_DATUM); canvas.setTextColor(TFT_WHITE);
    canvas.drawString("직접 그리기", 120, 237);
  }
}

void drawCalcScreen() {
  canvas.fillRoundRect(18, 30, 204, 52, 12, 0x111827U); canvas.drawRoundRect(18, 30, 204, 52, 12, 0x1E293BU);
  canvas.setFont(&lgfx::fonts::Font0); canvas.setTextDatum(TR_DATUM); canvas.setTextColor(0x94A3B8U); canvas.drawString(calcExpr, 212, 36);
  canvas.setFont(&lgfx::fonts::Font4); canvas.setTextDatum(BR_DATUM); canvas.setTextColor(calcError ? 0xFB7185U : TFT_WHITE); canvas.drawString(calcInput, 212, 77);
  for (int row = 0; row < 5; row++) {
    for (int col = 0; col < 4; col++) {
      int idx = row * 4 + col, bx = 16 + col * 53, by = 90 + row * 34;
      uint32_t bg = 0x1E293BU, fg = TFT_WHITE;
      if (idx == 0) bg = 0x9F1239U; else if (idx == 1 || idx == 2) bg = 0x334155U;
      else if (col == 3 && row < 4) bg = 0xD97706U; else if (idx == 19) bg = 0x0284C7U;
      if (calcFlashIdx == idx && calcFlashFrames > 0) { bg = TFT_WHITE; fg = TFT_BLACK; }
      canvas.fillRoundRect(bx, by, 48, 30, 9, bg);
      canvas.setFont(&lgfx::fonts::Font2); canvas.setTextDatum(MC_DATUM); canvas.setTextColor(fg);
      canvas.drawString(CALC_KEYS[idx], bx + 24, by + 15);
    }
  }
}

void drawFlashScreen() {
  uint32_t fillCol = TFT_WHITE;
  const char* label = "후레쉬 100% (순백)";
  if (flashSubMode == 1) { fillCol = 0xFFE4B5U; label = "따뜻한 전구색 무드등"; }
  else if (flashSubMode == 2) { fillCol = 0xFF1E1EU; label = "야간 시력보호 레드"; }
  else if (flashSubMode == 3) { fillCol = (((millis() / 160) % 2) == 0) ? TFT_WHITE : TFT_BLACK; label = "비상 점멸등 (SOS)"; }
  canvas.fillScreen(fillCol);
  if (millis() < flashHintUntilMs) {
    canvas.fillRoundRect(28, 210, 184, 46, 16, 0x0F172AU);
    canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(TC_DATUM); canvas.setTextColor(TFT_WHITE); canvas.drawString(label, 120, 217);
    canvas.setFont(&lgfx::fonts::Font0); canvas.setTextColor(0x94A3B8U); canvas.drawString("TAP: MODE | SWIPE: MENU", 120, 240);
  }
}

void drawCouplePopupOverlay() {
  if (couplePopupIdx < 0 || millis() >= couplePopupUntilMs) return;
  const CoupleQuickMsg& m = COUPLE_MSGS[couplePopupIdx];
  canvas.fillRoundRect(16, 48, 208, 184, 24, 0x131124U);
  canvas.drawRoundRect(16, 48, 208, 184, 24, m.color);
  canvas.drawRoundRect(18, 50, 204, 180, 22, m.color);

  canvas.fillCircle(110, 96, 13, m.color);
  canvas.fillCircle(130, 96, 13, m.color);
  canvas.fillTriangle(98, 100, 142, 100, 120, 126, m.color);

  canvas.setFont(&lgfx::fonts::efontKR_24); canvas.setTextDatum(MC_DATUM);
  canvas.setTextColor(TFT_WHITE); canvas.drawString(m.title, 120, 158);
  canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextColor(m.color);
  canvas.drawString(m.sub, 120, 190);
  canvas.setFont(&lgfx::fonts::efontKR_12); canvas.setTextColor(0x94A3B8U);
  canvas.drawString("(터치해서 닫기)", 120, 216);
}

void drawWifiSetupScreen() {
  canvas.fillScreen(0x0F172AU);
  canvas.setFont(&lgfx::fonts::efontKR_16); canvas.setTextDatum(TC_DATUM);
  canvas.setTextColor(0x38BDF8U); canvas.drawString("사진·그림판·설정 모드", 120, 38);
  canvas.setTextColor(TFT_WHITE); canvas.drawString("1. 와이파이 연결", 120, 82);
  canvas.setTextColor(0xFACC15U); canvas.drawString("RoboPet-Setup", 120, 106);
  canvas.setTextColor(0x94A3B8U); canvas.drawString("PW: 12345678", 120, 128);
  canvas.setTextColor(TFT_WHITE); canvas.drawString("2. 브라우저 접속", 120, 166);
  canvas.setTextColor(0x4ADE80U); canvas.drawString("192.168.4.1", 120, 190);
  canvas.setTextColor(0x64748BU); canvas.drawString("(종료: PWR 2번 클릭)", 120, 236);
}

// ============================================================
// 14. setup() & loop()
// ============================================================
void setup() {
  pinMode(PIN_SYS_EN, OUTPUT); digitalWrite(PIN_SYS_EN, HIGH);
  pinMode(PIN_SYS_OUT, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  Serial.begin(115200);

  prefs.begin("robopet", false);
  eyeColorIdx  = prefs.getUChar("color", 0);
  soundOn      = prefs.getBool("sound", true);
  ddayYear     = prefs.getInt("dd_y", 2026);
  ddayMonth    = prefs.getInt("dd_m", 1);
  ddayDay      = prefs.getInt("dd_d", 1);
  ddayLabel    = prefs.getString("dd_lbl", "우리 함께한 날");
  stepCount    = prefs.getUInt("steps", 0);
  stepGoal     = prefs.getUInt("st_goal", 8000);
  lastStepYday = prefs.getInt("st_day", -1);
  gameBest     = prefs.getInt("g_best", 0);

  mgInit();
  lwInit();
  wcInit();
  rsInit();
  scInit();
  naInit();
  vfInit();

  tft.init(); tft.setRotation(0); tft.setBrightness(BRIGHT_ACTIVE);
  canvas.setPsram(true);   canvas.setColorDepth(16);   canvas.createSprite(240, 280);
  drawBuf.setPsram(true);  drawBuf.setColorDepth(16);  drawBuf.createSprite(240, 280);
  photoBuf.setPsram(true); photoBuf.setColorDepth(16); photoBuf.createSprite(240, 280);

  fsReady = FFat.begin(true);
  loadDrawing();
  scanPhotos();
  vfScanSlots();

  initI2CPeripherals();
  startBLE();
  setCpuFrequencyMhz(80);
  lastActivityMs = millis();
  sfxBoot();
}

void loop() {
  static uint32_t frame = 0;
  static unsigned long lastFrameMs = 0;

  updateBuzzer();
  handlePowerButton();

  if (appMode == MODE_WIFI_SETUP) {
    server.handleClient();
    if (!wifiLiveDrawActive && millis() - lastFrameMs > 250) {
      lastFrameMs = millis();
      drawWifiSetupScreen();
      canvas.pushSprite(0, 0);
    }
    return;
  }

  processBleIncoming();
  handleTouch();
  pollIMU();
  updateShutterTimer();
  mgUpdate();
  lwUpdate();
  wcUpdate();
  scUpdate();
  naUpdate();
  vfUpdate();

  if (appMode == MODE_PHOTO && photoSlideshow && photoCount > 1 && millis() - lastSlideMs > 5000) {
    lastSlideMs = millis();
    stepPhoto(1);
  }

  if (screenAwake && !isDimmed && !memoEditMode && !shutterCounting &&
      appMode != MODE_FLASH && !mgIsActivePlay() && !lwIsBlockingDim() &&
      !scIsBlockingDim() && !naIsBlockingDim() && !vfIsBlockingDim() &&
      (millis() - lastActivityMs > DIM_TIMEOUT_MS)) {
    isDimmed = true;
    applyCurrentBrightness();
  }

  unsigned long frameInterval = isDimmed ? 55 : 22;
  if (millis() - lastFrameMs < frameInterval) { delay(isDimmed ? 12 : 2); return; }
  lastFrameMs = millis();
  frame++;
  if (!screenAwake) { delay(20); return; }

  if (currentMood != MOOD_NORMAL && millis() > moodEndMs) currentMood = MOOD_NORMAL;
  if (currentMood == MOOD_NORMAL) {
    if (blinkStage == 0 && millis() > nextBlinkMs) blinkStage = 1;
    else if (blinkStage == 1) { blinkAmt += 0.28f; if (blinkAmt >= 1.0f) { blinkAmt = 1.0f; blinkStage = 2; } }
    else if (blinkStage == 2) { blinkAmt -= 0.22f; if (blinkAmt <= 0.0f) { blinkAmt = 0.0f; blinkStage = 0; nextBlinkMs = millis() + random(2000, 4800); } }
    if (!touching && millis() > nextLookMs) { targetX = random(-20, 21); targetY = random(-10, 11); nextLookMs = millis() + random(1600, 3600); }
  } else { blinkAmt = 0; if (!touching) { targetX = 0; targetY = 0; } }
  eyeX += (targetX - eyeX) * 0.14f; eyeY += (targetY - eyeY) * 0.14f;

  for (int i = 0; i < 8; i++) {
    if (particles[i].life > 0) { particles[i].x += particles[i].vx; particles[i].y += particles[i].vy; particles[i].life -= 0.025f; }
  }
  if (isPlaying) marqueeX += 0.9f;
  for (int i = 0; i < 6; i++) if (btnFlash[i] > 0) btnFlash[i]--;
  if (calcFlashFrames > 0) calcFlashFrames--;
  if (shortsFlashFrames > 0) shortsFlashFrames--;

  canvas.fillScreen(TFT_BLACK);
  switch (appMode) {
    case MODE_LAUNCHER:   drawLauncherScreen(); break;
    case MODE_PET:        rsDrawPetScreen(frame); drawStatusBar(true); break;
    case MODE_CAT:        wcDrawScreen(frame); break;
    case MODE_CLOCK:      scDrawClockModeScreen(); break;
    case MODE_PHOTO:      drawPhotoScreen(); if (photoCount == 0 || millis() < photoHudUntilMs) drawStatusBar(true); break;
    case MODE_COUPLE_MSG: drawCoupleMsgScreen(); drawStatusBar(true); break;
    case MODE_MEMO:       drawMemoScreen(); if (!memoEditMode) drawStatusBar(true); break;
    case MODE_MUSIC:      drawMusicScreen(frame); drawStatusBar(true); break;
    case MODE_SHUTTER:    drawShutterScreen(); if (millis() >= shutterFlashUntilMs) drawStatusBar(true); break;
    case MODE_SHORTS:     drawShortsScreen(); drawStatusBar(true); break;
    case MODE_STEP:       drawPedometerScreen(); drawStatusBar(true); break;
    case MODE_GAME:       mgDraw(frame); break;
    case MODE_CALC:       drawCalcScreen(); drawStatusBar(true); break;
    case MODE_FLASH:      drawFlashScreen(); break;
    case MODE_WEATHER:    lwDrawWeatherScreen(frame); break;
    case MODE_BUS:        lwDrawBusScreen(); break;
    case MODE_FINDER:     lwDrawFinderScreen(frame); break;
    case MODE_TODO:       scDrawTodoScreen(); break;
    case MODE_AQUARIUM:   naDrawAquariumScreen(frame); break;
    case MODE_NAV:        naDrawNavScreen(frame); break;
    case MODE_VIDEO:      vfDrawScreen(); break;
    default: break;
  }
  drawCouplePopupOverlay();
  scDrawOverlays();
  lwDrawAlarmOverlay();
  canvas.pushSprite(0, 0);
}
