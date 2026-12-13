/*
  WA-NOTIF v8 (versi C3 + OLED + SUHU + RELAY KIPAS)
  ESP32-C3 Super Mini + OLED 1.3" I2C 128x64 (SH1106) + GPS NEO-6M + sensor suhu + relay kipas

  Tiga mode tampilan, dipilih dari aplikasi Android atau tombol (disimpan di memori ESP32):
    MODE 0  SPEEDOMETER (bawaan): KM/H, TRIP, VOLT, TEMP, status GPS (FIX, jumlah satelit, sinyal)
            - notif WA dan petunjuk arah Maps muncul sebagai popup, lalu kembali ke dashboard
    MODE 1  NAVIGASI PENUH: ikon belok, jarak, nama jalan, sisa jarak/ETA tampil terus
            - notif WA tetap muncul sebagai popup, lalu kembali ke layar navigasi
            - kalau belum ada data Maps tampil "Menunggu Google Maps"
            - kalau tidak ada data Maps 120 detik, navigasi dianggap selesai
    MODE 2  PERBANDINGAN GPS: kecepatan, sinyal, dan jumlah satelit GPS HP vs GPS NEO-6M berdampingan
            - notif WA dan petunjuk arah Maps muncul sebagai popup, lalu kembali ke layar perbandingan
  Lama popup WA dan Maps (2-60 detik) juga diatur dari aplikasi.
  Bar progres navigasi (mode speedometer dan navigasi): mulai kosong saat instruksi belok muncul,
  terisi ke kanan makin dekat belokan, penuh saat sampai. Hilang saat navigasi selesai / HP putus.

  SUHU + RELAY KIPAS (baru di v8):
    - Sensor NTC 10K (bawaan) atau DS18B20, pilih di TEMP_SENSOR. Suhu tampil di dashboard.
    - Relay kipas otomatis: nyala saat suhu >= batas nyala, mati saat <= batas mati (histeresis).
    - Tulisan "FAN" kecil muncul di dashboard saat relay menyala.
    - Sensor putus/korslet: suhu tampil "--" dan (kalau kipas aktif) kipas dinyalakan (FAN_FAILSAFE_ON).
    - Pengaturan kipas dan kalibrasi suhu disimpan di memori ESP32. Relay selalu mati saat booting.

  Sumber kecepatan dan trip:
    1) GPS NEO-6M di ESP32 (prioritas, kalau sudah fix)
    2) GPS HP lewat BLE (cadangan kalau NEO-6M belum fix)

  Library (Library Manager):
    - U8g2                 (olikraus)
    - NimBLE-Arduino 2.x   (h2zero)
    - TinyGPSPlus          (mikalhart)
    - OneWire + DallasTemperature (HANYA kalau TEMP_SENSOR 1 / DS18B20)
  Board: "ESP32C3 Dev Module"
         USB CDC On Boot: "Enabled"   (wajib, supaya Serial Monitor jalan)
         Kalau upload gagal: tahan tombol BOOT sambil colok USB.

  Wiring OLED I2C (4 pin) -> ESP32-C3 Super Mini (ubah di bagian PENGATURAN kalau beda):
    SDA -> GPIO6      SCL -> GPIO7
    VCC -> 3V3        GND -> GND

  Wiring GPS NEO-6M -> ESP32-C3 (TX dan RX disilang):
    TX  -> GPIO1  (RX ESP32)
    RX  -> GPIO0  (TX ESP32)
    VCC -> 3V3 (atau 5V kalau modul punya regulator)    GND -> GND

  Wiring SENSOR SUHU (NTC 10K):   3V3 -> R 10K -> GPIO4 -> NTC -> GND
    (DS18B20: data -> GPIO4 + resistor 4.7K ke 3V3, TEMP_SENSOR 1)

  Wiring RELAY KIPAS:  GPIO10 -> IN modul relay (5V, ada transistor/optocoupler), GND ESP = GND modul.
    Pasang resistor 10K GPIO10 ke GND (relay tidak klik saat booting). Kipas 12V lewat kontak NO + sekring.
    Kalau modul relay aktif-LOW, ubah RELAY_ACTIVE_HIGH jadi 0.

  Tombol ganti mode: GPIO9 (tombol BOOT bawaan board) ke GND.
  Voltase aki asli (opsional): pembagi tegangan ke GPIO3, lalu isi PIN_VOLT = 3.

  Kirim ke karakteristik ...0002 (teks UTF-8). Jawaban datang di karakteristik ...0003 (notify):
    WA|nama|isi pesan
    MAPS|judul|teks|subteks
    MAPSICON|nomor|total|hex     (ikon belok, 8 potongan x 64 byte)
    MAPS_END
    WA_CLEAR
    GPS|kecepatan_kmh|trip_meter|akurasi_m|jumlah_satelit|cn0_rata2
         (tiga field terakhir opsional, boleh dikosongkan atau tidak dikirim.
          akurasi_m = akurasi HP dalam meter, cn0_rata2 = sinyal rata-rata satelit HP dalam dB-Hz)
    CFG|SET|mode|detikWA|detikMaps     mode 0 = speedometer, 1 = navigasi penuh, 2 = perbandingan GPS
    CFG|GET
    CAL|STATUS
    CAL|VOLT|12.65                     kalibrasi voltase (angka multimeter)
    CAL|VRESET
    CAL|TEMP|85.0                      kalibrasi suhu (angka termometer)
    CAL|TRESET                         offset suhu kembali 0
    CAL|TEST|13.8|28                   paksa VOLT dan TEMP di layar (juga menguji relay)
    CAL|TESTOFF
    CAL|TRIPRESET                      nol-kan trip GPS lokal
    FAN|1|95|88                        kipas aktif, nyala >= 95 C, mati <= 88 C   (FAN|0 = nonaktif)
    FAN|GET                            lihat status kipas
    FAN|FORCE|1 / 0 / AUTO             tes relay: paksa nyala / mati / kembali otomatis
  Semua perintah juga bisa diketik di Serial Monitor (115200, Newline).
  Contoh uji tanpa aplikasi:
    CFG|SET|2|10|10
    GPS|40|1000|8|9|35
    FAN|1|40|35  lalu  CAL|TEST|13.8|50  (relay nyala)  ->  CAL|TESTOFF
*/

#include <U8g2lib.h>
#include <Wire.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <TinyGPSPlus.h>

// ================= PENGATURAN =================
#define MAPS_MIN_GAP_MS  4000UL      // jeda minimum antar kemunculan popup Maps
#define NAV_TIMEOUT_MS   120000UL    // tanpa data Maps selama ini = navigasi dianggap selesai
// Popup Maps (mode speedometer dan perbandingan) muncul lagi saat jarak ke belokan <= nilai ini (meter). Maks 8 nilai.
static const int MAPS_ALERTS[] = {1000, 750, 500, 250, 100, 50, 25};
#define N_ALERTS ((int)(sizeof(MAPS_ALERTS) / sizeof(MAPS_ALERTS[0])))

// OLED I2C
#define OLED_SDA 6
#define OLED_SCL 7

// GPS NEO-6M
#define GPS_RX_PIN 1                 // ke TX modul GPS
#define GPS_TX_PIN 0                 // ke RX modul GPS
#define GPS_BAUD     9600
#define TRIP_SAVE_MS 60000UL         // simpan trip ke flash paling cepat tiap 60 detik (hanya kalau berubah)

// Voltase aki asli (opsional). -1 = voltase simulasi
const int   PIN_VOLT = 3;           // contoh: 3 (GPIO3, ADC1)
const float VOLT_R1  = 47000.0f;     // resistor atas pembagi (ohm)
const float VOLT_R2  = 10000.0f;     // resistor bawah pembagi (ohm)

// Push button ganti layar / mode
#define BTN_MODE_PIN 9               // tombol BOOT bawaan, atau tombol luar ke GND

// Sensor suhu + relay kipas
#define TEMP_SENSOR        0         // 0 = NTC (pembagi tegangan), 1 = DS18B20
#define PIN_TEMP           4         // GPIO4 (ADC1)
#define PIN_RELAY          10
#define RELAY_ACTIVE_HIGH  1         // 1 = relay nyala saat pin HIGH, 0 = nyala saat LOW
#define FAN_FAILSAFE_ON    1         // 1 = sensor putus/korslet -> kipas dinyalakan (kalau fitur kipas aktif)
#define FAN_MIN_SWITCH_MS  5000UL    // jeda minimum antar ganti status relay
#define NTC_R_FIXED        10000.0f  // resistor ke 3V3 (ohm)
#define NTC_R0             10000.0f  // resistansi NTC pada NTC_T0
#define NTC_T0             25.0f
#define NTC_BETA           3950.0f   // lihat datasheet probe; ubah kalau pembacaan meleset jauh
#define VREF_MV            3300.0f

// ---------------- Layar ----------------
// Pin SCL dan SDA dilewatkan lewat konstruktor, supaya Wire dibuka di pin yang benar.
// Kalau tampilan bergeser atau ada noise 2 px di tepi, ganti ke SSD1306:
//   U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, OLED_SCL, OLED_SDA);
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE, OLED_SCL, OLED_SDA);

// ---------------- Pengaturan tersimpan ----------------
Preferences prefs;
uint8_t  navMode = 0;                // 0 speedometer, 1 navigasi penuh, 2 perbandingan GPS
uint32_t waPopupMs = 10000;          // lama popup WA
uint32_t mapsPopupMs = 10000;        // lama popup Maps (mode speedometer dan perbandingan)
float    voltCal = 1.0f;

void saveCfg() {
  prefs.putUChar("mode", navMode);
  prefs.putUChar("waS", (uint8_t)(waPopupMs / 1000));
  prefs.putUChar("mpS", (uint8_t)(mapsPopupMs / 1000));
}

// ---------------- GPS lokal (NEO-6M) ----------------
TinyGPSPlus gps;
double   localTripM = 0;             // trip dari GPS lokal (meter)
uint32_t localLastMs = 0;            // waktu update kecepatan lokal sebelumnya
bool     tripSeeded = false;         // sudah di-seed dari trip HP / flash
long     tripSavedM = 0;             // nilai trip terakhir yang tersimpan di flash
uint32_t lastTripSave = 0;

// SNR per satelit dari NEO-6M (kalimat NMEA GSV, 4 satelit per kalimat)
TinyGPSCustom gsvPrn[4], gsvSnr[4];
uint8_t  snrByPrn[65];
uint32_t snrSeen[65];

// ---------------- Data GPS dari HP (untuk layar perbandingan) ----------------
int      phoneSpeed = 0;
uint32_t phoneLastMs = 0;
float    phoneAcc = 1;              // akurasi HP (meter), -1 = tidak ada
int      phoneSats = 1;             // jumlah satelit HP, -1 = tidak ada
int      phoneCn0 = 0;               // sinyal rata-rata HP (dB-Hz), 0 = tidak ada

// ---------------- BLE ----------------
#define SERVICE_UUID "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define CHAR_UUID    "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   // HP -> ESP32
#define TX_UUID      "6e400003-b5a3-f393-e0a9-e50e24dcca9e"   // ESP32 -> HP (notify)
#define DEVICE_NAME  "WA-NOTIF"

struct Msg { char s[200]; };
QueueHandle_t msgQueue;
volatile bool bleConnected = false;
NimBLECharacteristic* txChar = nullptr;

class ServerCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* s, NimBLEConnInfo& info) override {
    bleConnected = true;
    Serial.println("[BLE] HP tersambung");
  }
  void onDisconnect(NimBLEServer* s, NimBLEConnInfo& info, int reason) override {
    bleConnected = false;
    Serial.printf("[BLE] HP putus (reason=%d), iklan dimulai ulang\n", reason);
    NimBLEDevice::startAdvertising();
  }
};

class CharCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    NimBLEAttValue v = c->getValue();
    Msg m;
    size_t n = v.length();
    if (n > sizeof(m.s) - 1) n = sizeof(m.s) - 1;
    memcpy(m.s, v.data(), n);
    m.s[n] = 0;
    if (xQueueSend(msgQueue, &m, 0) != pdTRUE) Serial.println("[BLE] antrean penuh - pesan dibuang");
  }
};

// Jawaban ke HP (dipotong 20 byte per kiriman) dan ke Serial
void bleReply(const String& r) {
  Serial.println("TX: " + r);
  if (!txChar || !bleConnected) return;
  for (size_t i = 0; i < r.length(); i += 20) {
    String p = r.substring(i, i + 20);
    txChar->setValue((const uint8_t*)p.c_str(), p.length());
    txChar->notify();
    delay(10);
  }
}

// ---------------- State layar ----------------
// Tipe enum tidak dipakai di tanda tangan fungsi (pakai int), supaya aman dari prototype otomatis Arduino IDE.
enum Screen { SC_DASH, SC_WA, SC_MAPS, SC_GPS };
int      screen = SC_DASH;
uint32_t screenUntil = 0;         // popup tampil sampai waktu ini
bool     dirty = true;
bool     connectedShown = false;

// WA
String waName, waBody;
int    waCount = 0;

int baseScreen() { return navMode == 1 ? SC_MAPS : (navMode == 2 ? SC_GPS : SC_DASH); }
void goBase() { screen = baseScreen(); waCount = 0; dirty = true; }


// ganti layar
void checkModeButton() {
  static bool lastReading = HIGH;
  static bool stableState = HIGH;
  static uint32_t lastDebounceMs = 0;

  bool reading = digitalRead(BTN_MODE_PIN);
  if (reading != lastReading) {
    lastDebounceMs = millis();
  }

  if ((millis() - lastDebounceMs) > 50) {
    if (reading != stableState) {
      stableState = reading;
      if (stableState == LOW) {
        navMode = (navMode + 1) % 3; // Berpindah: 0 -> 1 -> 2 -> 0
        saveCfg();
        goBase();
        bleReply("OK mode=" + String(navMode));
        Serial.printf("[BTN] Ganti layar ke MODE %d\n", navMode);
      }
    }
  }
  lastReading = reading;
}


// Maps
String   mTitle, mText, mSub;
bool     mapsActive = false;
uint32_t lastMapsMs = 0;          // kapan data Maps terakhir diterima
String   lastSig;
uint8_t  alertsDone = 0;
uint32_t lastMapsTrigger = 0;

// Progres navigasi: jarak saat instruksi muncul (titik awal bar) vs jarak sekarang
String   progSig;
long     progStartM = -1;         // jarak (m) saat instruksi baru muncul
long     progNowM = -1;           // jarak (m) terakhir dari Maps

#define ICON_W      64
#define ICON_BYTES  512
#define ICON_CHUNK  64
#define ICON_CHUNKS 8
uint8_t  iconBuf[ICON_BYTES];
uint8_t  iconTmp[ICON_BYTES];
uint16_t iconMask = 0;
bool     iconValid = false;

// ---------------- Util teks ----------------
String field(const String& s, int idx) {
  int start = 0;
  for (int i = 0; i < idx; i++) {
    start = s.indexOf('|', start);
    if (start < 0) return "";
    start++;
  }
  int end = s.indexOf('|', start);
  return (end < 0) ? s.substring(start) : s.substring(start, end);
}

String asciiOnly(const String& s) {
  String o;
  o.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    char ch = s[i];
    if (ch >= 32 && ch <= 126) o += ch;
  }
  return o;
}

uint8_t hexNib(char c) { return (c <= '9') ? (c - '0') : ((c & ~0x20) - 'A' + 10); }

// Cari "300 m" / "1,2 km" di teks. Hasilnya dikembalikan dan dihapus dari s.
String extractDist(String& s) {
  int n = s.length();
  for (int i = 0; i < n; i++) {
    if (!isDigit(s[i])) continue;
    if (i > 0 && (isDigit(s[i - 1]) || s[i - 1] == '.' || s[i - 1] == ',')) continue;
    int j = i;
    while (j < n && (isDigit(s[j]) ||
           ((s[j] == '.' || s[j] == ',') && j + 1 < n && isDigit(s[j + 1])))) j++;
    int k = j;
    while (k < n && s[k] == ' ') k++;
    int u = -1;
    if (k + 1 < n && s[k] == 'k' && s[k + 1] == 'm') u = k + 2;
    else if (k < n && s[k] == 'm') u = k + 1;
    if (u < 0) continue;
    if (u < n && isAlpha(s[u])) continue;
    String d = s.substring(i, u);
    s.remove(i, u - i);
    while (s.length() && (s[0] == ' ' || s[0] == '-' || s[0] == ',' || s[0] == '.' || s[0] == ':')) s.remove(0, 1);
    s.trim();
    return d;
  }
  return "";
}

long distMeters(const String& d) {
  if (d.length() == 0) return -1;
  String num;
  for (size_t i = 0; i < d.length(); i++) {
    char c = d[i];
    if (isDigit(c)) num += c;
    else if (c == ',' || c == '.') num += '.';
    else break;
  }
  float v = num.toFloat();
  return (d.indexOf("km") >= 0) ? (long)(v * 1000.0f) : (long)v;
}

String stripDigits(const String& s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) if (!isDigit(s[i])) o += s[i];
  o.trim();
  return o;
}

// Perbarui titik awal dan jarak sekarang untuk bar progres. Dipanggil tiap data MAPS (semua mode).
void progressUpdate(const String& title, const String& text) {
  String t = title, x = text;
  String dist = extractDist(t);
  if (dist.length() == 0) dist = extractDist(x);
  long m = distMeters(dist);
  if (m < 0) return;                                   // tidak ada jarak di teks: bar dibiarkan
  String instr = t;
  if (x.length()) instr += (instr.length() ? " " : "") + x;
  instr.trim();
  String sig = stripDigits(instr);

  // Etape baru: instruksi berganti, jarak melompat naik (belokan berikutnya / reroute), atau belum ada titik awal
  bool newLeg = (progStartM < 0) || (sig != progSig) || (m > progNowM + 50) || (m > progStartM);
  if (newLeg) { progSig = sig; progStartM = m; }
  progNowM = m;
}

// 0.0 (baru muncul) .. 1.0 (sampai di belokan). -1 = tidak ada navigasi / belum ada data
float navProgress() {
  if (!mapsActive || progStartM <= 0 || progNowM < 0) return -1;
  float p = (float)(progStartM - progNowM) / (float)progStartM;
  return constrain(p, 0.0f, 1.0f);
}

// ---------------- Util gambar (U8g2) ----------------
// Lebar teks (piksel) dengan font yang sedang aktif
int textW(const String& s) { return u8g2.getStrWidth(s.c_str()); }

// Teks rata tengah di sekitar titik cx
void drawCenter(const String& s, int cx, int y) {
  u8g2.drawStr(cx - textW(s) / 2, y, s.c_str());
}

void drawLine1(String s, int x, int y, int w) {
  if (textW(s) > w) {
    while (s.length() > 1 && textW(s + "..") > w) s.remove(s.length() - 1);
    s += "..";
  }
  u8g2.drawStr(x, y, s.c_str());
}

int drawWrapped(const String& s, int x, int y, int w, int maxLines, int lh) {
  int lines = 0, i = 0, n = s.length();
  String line = "";
  while (i < n && lines < maxLines) {
    int sp = s.indexOf(' ', i);
    if (sp < 0) sp = n;
    String word = s.substring(i, sp);
    i = sp + 1;
    if (word.length() == 0) continue;
    String test = line.length() ? line + " " + word : word;
    if (textW(test) <= w) { line = test; continue; }
    if (line.length()) {
      u8g2.drawStr(x, y + lines * lh, line.c_str());
      lines++;
      line = "";
      if (lines >= maxLines) return lines;
    }
    while (textW(word) > w && word.length() > 1) {
      int k = word.length() - 1;
      while (k > 1 && textW(word.substring(0, k)) > w) k--;
      u8g2.drawStr(x, y + lines * lh, word.substring(0, k).c_str());
      lines++;
      word = word.substring(k);
      if (lines >= maxLines) return lines;
    }
    line = word;
  }
  if (line.length() && lines < maxLines) {
    u8g2.drawStr(x, y + lines * lh, line.c_str());
    lines++;
  }
  return lines;
}

// ---------------- Dashboard ----------------
String dashSpeed = "--";
String dashTrip  = "---.-";
String dashVolt  = "13.8";
String dashTemp  = "--";
bool dashGpsFix = false;
int  dashSats = 0;
int  dashSnr = 0;                 // rata-rata SNR NEO-6M (dB-Hz)

int      gpsSpeed = 0;
long     gpsTripM = 0;           // -1 = belum ada data
uint32_t gpsLastMs = 0;

float voltRaw = 0, voltFilt = 0, voltShown = 0;
bool  testMode = false, needResync = true;
float testVolt = 13.8f, testTemp = 28.0f;
uint32_t simLastUpdate = 0;

// Data GPS dianggap segar kalau baru diterima (dari NEO-6M atau dari HP)
bool gpsFresh() { return gpsLastMs != 0 && (millis() - gpsLastMs) < 5000; }

// NEO-6M sudah fix dan datanya baru
bool localGpsActive() {
  return gps.location.isValid() && gps.location.age() < 3000;
}

// Baca NMEA dari NEO-6M, hitung kecepatan dan trip
void readLocalGps() {
  while (Serial1.available()) gps.encode(Serial1.read());

  // Simpan SNR per satelit dari kalimat GSV
  for (int i = 0; i < 4; i++) {
    if (gsvSnr[i].isUpdated() || gsvPrn[i].isUpdated()) {
      int prn = atoi(gsvPrn[i].value());
      int snr = atoi(gsvSnr[i].value());
      if (prn > 0 && prn <= 64) {
        snrByPrn[prn] = (uint8_t)constrain(snr, 0, 99);
        snrSeen[prn] = millis();
      }
    }
  }

  if (gps.speed.isUpdated() && localGpsActive()) {
    uint32_t now = millis();

    // Pertama kali fix: lanjutkan dari trip yang tersimpan (atau dari trip HP kalau lebih besar)
    if (!tripSeeded) {
      if (gpsTripM > localTripM) localTripM = (double)gpsTripM;
      tripSeeded = true;
    }

    float kmh = gps.speed.kmph();
    if (kmh < 2.0f) kmh = 0;                          // buang noise saat diam
    if (localLastMs != 0 && kmh > 0) {
      float dt = (now - localLastMs) / 1000.0f;
      if (dt < 3.0f) localTripM += (kmh / 3.6f) * dt; // abaikan celah lama (fix sempat hilang)
    }
    localLastMs = now;
    gpsSpeed = (int)lroundf(kmh);
    gpsTripM = (long)localTripM;
    gpsLastMs = now;
  }
}

// Simpan trip ke flash secara berkala, hanya kalau berubah
void saveTripIfNeeded() {
  if (millis() - lastTripSave < TRIP_SAVE_MS) return;
  lastTripSave = millis();
  long t = (long)localTripM;
  if (t != tripSavedM) {
    prefs.putULong("tripM", (uint32_t)t);
    tripSavedM = t;
  }
}

float readAdcMv(int pin) {
  uint16_t v[16];
  for (int i = 0; i < 16; i++) v[i] = analogReadMilliVolts(pin);
  for (int i = 1; i < 16; i++) {
    uint16_t x = v[i];
    int j = i - 1;
    while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; }
    v[j + 1] = x;
  }
  uint32_t sum = 0;
  for (int i = 4; i < 12; i++) sum += v[i];
  return sum / 8.0f;
}

// ---------------- Kekuatan sinyal GPS ----------------
// Rata-rata SNR (dB-Hz) satelit yang terlacak NEO-6M dalam 5 detik terakhir
void gpsSignalStats(int& tracked, int& avg) {
  uint32_t now = millis();
  int sum = 0;
  tracked = 0;
  for (int p = 1; p <= 64; p++) {
    if (snrByPrn[p] > 0 && now - snrSeen[p] < 5000) { sum += snrByPrn[p]; tracked++; }
  }
  avg = tracked ? sum / tracked : 0;
}

// SNR (dB-Hz) -> 0..4 batang
int snrLevel(int s) { return s >= 38 ? 4 : (s >= 32 ? 3 : (s >= 25 ? 2 : (s >= 15 ? 1 : 0))); }

// Akurasi HP (meter) -> 0..4 batang (makin kecil makin bagus)
int accLevel(float a) {
  if (a < 0) return 0;
  return a <= 5 ? 4 : (a <= 10 ? 3 : (a <= 20 ? 2 : (a <= 50 ? 1 : 0)));
}

// Batang sinyal 4 tingkat (monokrom: batang terisi = aktif, garis tipis = mati).
// x = kiri, yb = dasar (baris di bawah batang)
void drawBars(int x, int yb, int n) {
  for (int i = 0; i < 4; i++) {
    int h = 2 + i * 2;
    if (i < n) u8g2.drawBox(x + i * 5, yb - h, 3, h);
    else       u8g2.drawHLine(x + i * 5, yb - 1, 3);
  }
}

// ---------------- Suhu & relay kipas ----------------
#if TEMP_SENSOR == 1
#include <OneWire.h>
#include <DallasTemperature.h>
OneWire oneWire(PIN_TEMP);
DallasTemperature ds(&oneWire);
#endif

float   tempRawC = 0, tempC = 0, tempOffset = 0;   // terkalibrasi = mentah + offset
bool    tempValid = false;
uint8_t tempBad = 0;

bool     fanEnabled = false;
int      fanOnC = 95, fanOffC = 88;
int      fanForce = -1;                 // -1 otomatis, 0 paksa mati, 1 paksa nyala (untuk tes)
bool     relayOn = false;
uint32_t relayChangedMs = 0;
bool     dashFan = false;

bool readTempRaw(float& out) {
#if TEMP_SENSOR == 1
  float c = ds.getTempCByIndex(0);       // hasil konversi sebelumnya (tidak menahan program)
  ds.requestTemperatures();
  if (c < -100.0f || c > 150.0f) return false;
  out = c;
  return true;
#else
  float mv = readAdcMv(PIN_TEMP);
  if (mv < 80.0f || mv > VREF_MV - 80.0f) return false;      // putus atau korslet
  float r = NTC_R_FIXED * mv / (VREF_MV - mv);
  float t = 1.0f / (1.0f / (NTC_T0 + 273.15f) + logf(r / NTC_R0) / NTC_BETA) - 273.15f;
  if (t < -30.0f || t > 150.0f) return false;
  out = t;
  return true;
#endif
}

void updateTemp() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 500) return;
  last = now;
  float t;
  if (readTempRaw(t)) {
    tempRawC = t;
    float c = t + tempOffset;
    if (!tempValid) tempC = c;
    tempC += 0.25f * (c - tempC);                             // haluskan
    tempValid = true;
    tempBad = 0;
  } else if (++tempBad >= 6) {                                // gagal ~3 detik berturut-turut
    tempValid = false;
    tempBad = 6;
  }
}

void setRelay(bool on) {
  if (on == relayOn) return;
  relayOn = on;
  relayChangedMs = millis();
  digitalWrite(PIN_RELAY, (on == (bool)RELAY_ACTIVE_HIGH) ? HIGH : LOW);
  Serial.printf("[FAN] relay %s\n", on ? "NYALA" : "MATI");
}

void updateFan() {
  float tl = testMode ? testTemp : tempC;       // mode uji (CAL|TEST) juga menguji relay
  bool  valid = testMode ? true : tempValid;
  bool  want = relayOn;
  if (fanForce >= 0)       want = (fanForce == 1);
  else if (!fanEnabled)    want = false;
  else if (!valid)         want = FAN_FAILSAFE_ON;
  else if (tl >= fanOnC)   want = true;
  else if (tl <= fanOffC)  want = false;
  if (want != relayOn && (relayChangedMs == 0 || fanForce >= 0 || millis() - relayChangedMs >= FAN_MIN_SWITCH_MS))
    setRelay(want);
}

void replyFan() {
  char b[80];
  if (tempValid) snprintf(b, sizeof(b), "FAN en=%d on=%d off=%d relay=%d T=%.1f", (int)fanEnabled, fanOnC, fanOffC, (int)relayOn, tempC);
  else           snprintf(b, sizeof(b), "FAN en=%d on=%d off=%d relay=%d T=--", (int)fanEnabled, fanOnC, fanOffC, (int)relayOn);
  bleReply(b);
}

// FAN|1|95|88     aktif, nyala >= 95 C, mati <= 88 C      FAN|0   nonaktif
// FAN|GET         FAN|FORCE|1 / 0 / AUTO  (tes relay)
void handleFan(const String& s) {
  String c = field(s, 1);
  c.toUpperCase();
  if (c == "GET") { replyFan(); return; }
  if (c == "FORCE") {
    String v = field(s, 2);
    v.toUpperCase();
    fanForce = (v == "1") ? 1 : (v == "0" ? 0 : -1);
    replyFan();
    return;
  }
  if (c != "0" && c != "1") { bleReply("ERR perintah"); return; }
  fanEnabled = (c == "1");
  String a = field(s, 2), b = field(s, 3);
  if (a.length()) fanOnC  = constrain(a.toInt(), 40, 130);
  if (b.length()) fanOffC = constrain(b.toInt(), 30, 128);
  if (fanOffC > fanOnC - 2) fanOffC = fanOnC - 2;             // jarak histeresis minimal 2 derajat
  prefs.putBool("fanEn", fanEnabled);
  prefs.putUChar("fanOn", (uint8_t)fanOnC);
  prefs.putUChar("fanOf", (uint8_t)fanOffC);
  replyFan();
}

// KM/H dan TRIP dari GPS (NEO-6M atau HP). VOLT asli (kalau PIN_VOLT diisi) atau simulasi. TEMP dari sensor.
void updateDashboard() {
  uint32_t now = millis();
  if (now - simLastUpdate < 100) return;
  simLastUpdate = now;
  char buf[16];

  String spd = gpsFresh() ? String(gpsSpeed) : String("--");
  String trip = "---.-";
  if (gpsTripM >= 0) {
    snprintf(buf, sizeof(buf), "%03lu.%lu", (unsigned long)((gpsTripM / 1000) % 1000), (unsigned long)((gpsTripM % 1000) / 100));
    trip = buf;
  }

  if (PIN_VOLT >= 0) {
    voltRaw = readAdcMv(PIN_VOLT) / 1000.0f * ((VOLT_R1 + VOLT_R2) / VOLT_R2);
  } else {
    float ph = (now % 12000UL) / 12000.0f;
    voltRaw = 12.8f + ((ph < 0.5f) ? ph * 2.0f : 2.0f - ph * 2.0f) * 1.6f;
  }
  float v = voltRaw * voltCal;

  int temp = tempValid ? (int)lroundf(tempC) : -999;          // -999 = sensor bermasalah

  if (testMode) { v = testVolt; temp = (int)lroundf(testTemp); }
  if (testMode || needResync) {
    voltFilt = v;
    voltShown = lroundf(v * 10.0f) / 10.0f;
    needResync = false;
  }
  voltFilt += 0.2f * (v - voltFilt);
  if (fabsf(voltFilt - voltShown) >= 0.07f) voltShown = lroundf(voltFilt * 10.0f) / 10.0f;

  snprintf(buf, sizeof(buf), "%.1f", voltShown);
  String vs = buf;
  String ts = (temp == -999) ? String("--") : String(temp);

  bool fix = localGpsActive();
  int  sats = gps.satellites.isValid() ? (int)gps.satellites.value() : 0;
  int  tracked, snrAvg;
  gpsSignalStats(tracked, snrAvg);
  bool fanNow = relayOn;

  bool speedChanged = (spd != dashSpeed);
  if (speedChanged || trip != dashTrip || vs != dashVolt || ts != dashTemp ||
      fix != dashGpsFix || sats != dashSats || snrAvg != dashSnr || fanNow != dashFan) {
    dashSpeed = spd; dashTrip = trip; dashVolt = vs; dashTemp = ts;
    dashGpsFix = fix; dashSats = sats; dashSnr = snrAvg; dashFan = fanNow;
    if (screen == SC_DASH || (screen == SC_MAPS && speedChanged)) dirty = true;
  }
}

void drawDashboard() {
  u8g2.clearBuffer();
  u8g2.setDrawColor(1);

  // Atas: KM/H (kiri, besar) dan TRIP (kanan)
  u8g2.setFont(u8g2_font_5x7_tr);
  u8g2.drawStr(0, 0, "KM/H");
  u8g2.drawStr(86, 0, "TRIP");
  u8g2.setFont(u8g2_font_logisoso28_tr);
  u8g2.drawStr(0, 9, dashSpeed.c_str());
  u8g2.setFont(u8g2_font_7x13B_tr);
  u8g2.drawStr(86, 11, dashTrip.c_str());
  u8g2.setFont(u8g2_font_5x7_tr);
  u8g2.drawStr(86, 27, "km");
  u8g2.drawVLine(80, 0, 40);
  u8g2.drawHLine(0, 40, 128);

  // Tengah: VOLT (kiri) dan TEMP (kanan)
  u8g2.setFont(u8g2_font_helvB10_tr);
  u8g2.drawStr(2, 43, (dashVolt + " V").c_str());
  u8g2.drawStr(70, 43, (dashTemp + " C").c_str());
  if (dashFan) { u8g2.setFont(u8g2_font_5x7_tr); u8g2.drawStr(110, 46, "FAN"); }   // kipas menyala
  u8g2.drawVLine(64, 43, 10);
  u8g2.drawHLine(0, 54, 128);
  float navP = navProgress();
  if (navP >= 0) {                                      // progres navigasi: bar tebal 3 px dari kiri ke kanan
    u8g2.drawBox(0, 53, (int)(navP * 126), 3);
    u8g2.drawBox(126, 52, 2, 5);                        // penanda titik belokan
  }

  // Bawah: status GPS + jumlah satelit + kekuatan sinyal
  u8g2.setFont(u8g2_font_5x7_tr);
  if (dashGpsFix) u8g2.drawDisc(3, 59, 3);
  else            u8g2.drawCircle(3, 59, 3);
  u8g2.drawStr(9, 56, dashGpsFix ? "FIX" : "NO FIX");
  u8g2.drawStr(52, 56, ("SAT " + String(dashSats)).c_str());
  drawBars(100, 63, snrLevel(dashSnr));

  u8g2.sendBuffer();
  dirty = false;
}

// ---------------- Layar perbandingan GPS HP vs NEO-6M ----------------
void drawGpsCompare() {
  u8g2.clearBuffer();
  u8g2.setDrawColor(1);
  u8g2.setFont(u8g2_font_6x10_tr);
  drawCenter("HP", 32, 0);
  drawCenter("NEO", 96, 0);
  u8g2.drawHLine(0, 11, 128);
  u8g2.drawVLine(64, 0, 55);

  uint32_t now = millis();
  bool phoneOk = phoneLastMs != 0 && now - phoneLastMs < 5000;
  bool neoOk = localGpsActive();
  int neoSpd = 0;
  if (neoOk) {
    float k = gps.speed.kmph();
    if (k < 2.0f) k = 0;
    neoSpd = (int)lroundf(k);
  }
  int tracked, avg;
  gpsSignalStats(tracked, avg);
  int neoSats = gps.satellites.isValid() ? (int)gps.satellites.value() : 0;

  // Kecepatan (km/h)
  u8g2.setFont(u8g2_font_logisoso22_tr);
  drawCenter(phoneOk ? String(phoneSpeed) : String("--"), 32, 14);
  drawCenter(neoOk ? String(neoSpd) : String("--"), 96, 14);

  // Sinyal: HP pakai dB-Hz kalau ada, kalau tidak pakai akurasi (meter)
  String hpSig = "--";
  int hpLv = 0;
  if (phoneOk) {
    if (phoneCn0 > 0)       { hpSig = String(phoneCn0) + " dB"; hpLv = snrLevel(phoneCn0); }
    else if (phoneAcc >= 0) { hpSig = String((int)lroundf(phoneAcc)) + " m"; hpLv = accLevel(phoneAcc); }
  }
  String neoSig = tracked > 0 ? String(avg) + " dB" : String("--");
  int neoLv = snrLevel(avg);

  u8g2.setFont(u8g2_font_6x10_tr);
  u8g2.drawStr(6, 38, hpSig.c_str());
  u8g2.drawStr(70, 38, neoSig.c_str());
  drawBars(42, 48, hpLv);
  drawBars(106, 48, neoLv);

  // Satelit
  u8g2.setFont(u8g2_font_5x7_tr);
  drawCenter((phoneOk && phoneSats >= 0) ? "SAT " + String(phoneSats) : String("SAT --"), 32, 49);
  drawCenter("SAT " + String(neoSats), 96, 49);

  // Selisih kecepatan
  if (phoneOk && neoOk) drawCenter("SELISIH " + String(abs(phoneSpeed - neoSpd)) + " km/h", 64, 57);
  else                  drawCenter("SELISIH --", 64, 57);

  u8g2.sendBuffer();
  dirty = false;
}

// ---------------- Panah belok (cadangan kalau ikon dari HP tidak ada) ----------------
enum Dir { D_NONE, D_UP, D_LEFT, D_RIGHT, D_UTURN };

int detectDir(String s) {
  s.toLowerCase();
  if (s.indexOf("putar balik") >= 0 || s.indexOf("u-turn") >= 0) return D_UTURN;
  if (s.indexOf("kiri") >= 0 || s.indexOf("left") >= 0) return D_LEFT;
  if (s.indexOf("kanan") >= 0 || s.indexOf("right") >= 0) return D_RIGHT;
  if (s.indexOf("lurus") >= 0 || s.indexOf("terus") >= 0 ||
      s.indexOf("straight") >= 0 || s.indexOf("continue") >= 0) return D_UP;
  return D_NONE;
}

// Panah digambar di area ikon (64x64), pusat (cx, cy). drawTriangle di U8g2 = segitiga terisi.
void drawArrow(int d, int cx, int cy) {
  switch (d) {
    case D_UP:
      u8g2.drawTriangle(cx, cy - 28, cx - 20, cy, cx + 20, cy);
      u8g2.drawBox(cx - 7, cy, 14, 26);
      break;
    case D_LEFT:
      u8g2.drawTriangle(cx - 28, cy, cx, cy - 20, cx, cy + 20);
      u8g2.drawBox(cx, cy - 7, 26, 14);
      break;
    case D_RIGHT:
      u8g2.drawTriangle(cx + 28, cy, cx, cy - 20, cx, cy + 20);
      u8g2.drawBox(cx - 26, cy - 7, 26, 14);
      break;
    case D_UTURN:
      u8g2.setFont(u8g2_font_helvB10_tr);
      drawCenter("U-TURN", cx, cy - 5);
      break;
    default:
      u8g2.drawDisc(cx, cy, 8);
  }
}

// Ikon belok asli dari Maps (64x64, 1 bit, bit paling kiri = bit paling atas dari tiap byte)
void drawIcon(int x0, int y0) {
  for (int y = 0; y < ICON_W; y++) {
    for (int x = 0; x < ICON_W; x++) {
      if (iconBuf[y * (ICON_W / 8) + (x >> 3)] & (0x80 >> (x & 7))) u8g2.drawPixel(x0 + x, y0 + y);
    }
  }
}

// ---------------- Tampilan notifikasi dan navigasi ----------------
void drawWa() {
  u8g2.setDrawColor(1);
  u8g2.drawRBox(0, 0, 20, 15, 3);
  u8g2.setDrawColor(0);
  u8g2.setFont(u8g2_font_helvB08_tr);
  u8g2.drawStr(3, 3, "WA");
  u8g2.setDrawColor(1);

  u8g2.setFont(u8g2_font_helvB10_tr);
  drawLine1(waName, 25, 2, 102);
  u8g2.drawHLine(0, 16, 128);

  u8g2.setFont(u8g2_font_6x10_tr);
  drawWrapped(waBody, 0, 19, 128, waCount > 1 ? 3 : 4, 11);

  if (waCount > 1) {
    u8g2.drawStr(0, 53, (String(waCount) + " pesan baru").c_str());
  }
}

// Kecepatan kecil (dipakai saat belum ada data Maps)
void drawSpeedFooter() {
  if (!gpsFresh()) return;
  u8g2.setFont(u8g2_font_6x10_tr);
  drawCenter(dashSpeed + " km/h", 64, 53);
}

void drawMaps() {
  u8g2.setDrawColor(1);

  if (!mapsActive) {                                   // mode navigasi penuh, belum ada data Maps
    u8g2.setFont(u8g2_font_helvB12_tr);
    drawCenter("NAVIGASI", 64, 8);
    u8g2.setFont(u8g2_font_6x10_tr);
    drawCenter("Menunggu Google Maps", 64, 30);
    drawSpeedFooter();
    return;
  }

  // 1) Ikon belok di kiri: asli dari Maps kalau ada, kalau tidak panah gambar sendiri
  if (iconValid) drawIcon(0, 0);
  else           drawArrow(detectDir(mTitle + " " + mText), 32, 30);
  u8g2.drawVLine(65, 0, 64);

  // 2) Jarak ke belokan
  String t = mTitle, x = mText;
  String dist = extractDist(t);
  if (dist.length() == 0) dist = extractDist(x);
  String instr = t;
  if (x.length()) instr += (instr.length() ? " " : "") + x;
  instr.trim();

  const int RX = 69;                                   // kolom kanan
  const int RW = 58;
  int y = 2;
  if (dist.length()) {
    u8g2.setFont(u8g2_font_helvB12_tr);
    drawLine1(dist, RX, y, RW);
    y = 16;
  }

  // 3) Instruksi / nama jalan
  u8g2.setFont(u8g2_font_5x7_tr);
  drawWrapped(instr, RX, y, RW, dist.length() ? 3 : 4, 9);

  // 4) Subteks (sisa jarak / perkiraan tiba)
  if (mSub.length()) {
    u8g2.setFont(u8g2_font_4x6_tr);
    drawLine1(mSub, RX, 44, RW);
  }

  // 5) Kecepatan kecil
  if (gpsFresh()) {
    u8g2.setFont(u8g2_font_5x7_tr);
    u8g2.drawStr(RX, 52, (dashSpeed + " km/h").c_str());
  }

  // 6) Bar progres ke belokan (kiri ke kanan)
  float navP = navProgress();
  if (navP >= 0) {
    u8g2.drawFrame(RX, 60, RW, 4);
    int w = (int)(navP * (RW - 2));
    if (w > 0) u8g2.drawBox(RX + 1, 61, w, 2);
  }
}

void renderNotif() {
  u8g2.clearBuffer();
  if (screen == SC_WA) drawWa();
  else                 drawMaps();
  u8g2.sendBuffer();
  dirty = false;
}

void render() {
  if (screen == SC_DASH)     drawDashboard();
  else if (screen == SC_GPS) drawGpsCompare();
  else                       renderNotif();
}

// ---------------- Logika popup Maps (mode speedometer dan perbandingan) ----------------
// Muncul kalau (a) instruksi/jalan baru, atau (b) jarak ke belokan baru melewati ambang MAPS_ALERTS.
void mapsUpdate() {
  String t = mTitle, x = mText;
  String dist = extractDist(t);
  if (dist.length() == 0) dist = extractDist(x);
  String instr = t;
  if (x.length()) instr += (instr.length() ? " " : "") + x;
  instr.trim();

  String sig = stripDigits(instr);
  long meters = distMeters(dist);

  bool newInstr = (sig.length() > 0 && sig != lastSig);
  uint8_t mask = newInstr ? 0 : alertsDone;
  bool alert = false;
  if (meters >= 0) {
    for (int i = 0; i < N_ALERTS && i < 8; i++) {
      if (meters <= MAPS_ALERTS[i] && !(mask & (1 << i))) {
        mask |= (1 << i);
        if (!newInstr) alert = true;
      }
    }
  }

  if ((newInstr || alert) && millis() - lastMapsTrigger >= MAPS_MIN_GAP_MS) {
    lastSig = sig;
    alertsDone = mask;
    lastMapsTrigger = millis();
    screen = SC_MAPS;
    screenUntil = millis() + mapsPopupMs;
    Serial.printf("  MAPS popup (%s) jarak=%ld m\n", newInstr ? "instruksi baru" : "ambang jarak", meters);
  }
}

void mapsReset() {
  mapsActive = false;
  progStartM = -1;
  progNowM = -1;
  progSig = "";
  iconValid = false;
  lastSig = "";
  alertsDone = 0;
}

// ---------------- Pengaturan dan kalibrasi ----------------
void handleCfg(const String& s) {
  String cmd = field(s, 1);
  cmd.toUpperCase();
  if (cmd == "SET") {
    uint8_t m = (uint8_t)constrain(field(s, 2).toInt(), 0, 2);
    uint32_t w = constrain(field(s, 3).toInt(), 2, 60) * 1000UL;
    uint32_t p = constrain(field(s, 4).toInt(), 2, 60) * 1000UL;
    bool modeChanged = (m != navMode);
    bool changed = modeChanged || w != waPopupMs || p != mapsPopupMs;
    navMode = m; waPopupMs = w; mapsPopupMs = p;
    if (changed) saveCfg();                      // tulis ke memori hanya kalau berubah
    if (modeChanged) goBase();
    bleReply("OK mode=" + String(navMode));
  } else if (cmd == "GET") {
    char b[48];
    snprintf(b, sizeof(b), "M=%d WA=%lu MP=%lu", navMode, (unsigned long)(waPopupMs / 1000), (unsigned long)(mapsPopupMs / 1000));
    bleReply(b);
  } else {
    bleReply("ERR perintah");
  }
}

void handleCal(const String& s) {
  String cmd = field(s, 1);
  cmd.toUpperCase();
  if (cmd == "STATUS") {
    char b[110];
    snprintf(b, sizeof(b), "V=%.1f raw=%.2f k=%.3f %s T=%.1f raw=%.1f off=%.1f %s",
             voltShown, voltRaw, voltCal, PIN_VOLT < 0 ? "SIM" : "ADC",
             tempC, tempRawC, tempOffset, tempValid ? "OK" : "SENSOR?");
    bleReply(b);
  } else if (cmd == "VOLT") {
    String a = field(s, 2);
    a.replace(',', '.');
    float actual = a.toFloat();
    if (voltRaw < 1.0f || actual < 5.0f || actual > 20.0f) { bleReply("ERR nilai"); return; }
    float c = actual / voltRaw;
    if (c < 0.5f || c > 1.5f) { bleReply("ERR cek pembagi"); return; }
    voltCal = c;
    prefs.putFloat("vCal", voltCal);
    needResync = true;
    bleReply("OK k=" + String(voltCal, 3));
  } else if (cmd == "VRESET") {
    voltCal = 1.0f;
    prefs.putFloat("vCal", voltCal);
    needResync = true;
    bleReply("OK reset k=1.000");
  } else if (cmd == "TEST") {
    String a = field(s, 2), b = field(s, 3);
    a.replace(',', '.');
    b.replace(',', '.');
    testVolt = constrain(a.toFloat(), 9.0f, 16.0f);
    testTemp = constrain(b.toFloat(), 0.0f, 120.0f);
    testMode = true;
    bleReply("OK uji aktif");
  } else if (cmd == "TESTOFF") {
    testMode = false;
    needResync = true;
    bleReply("OK normal");
  } else if (cmd == "TRIPRESET") {
    localTripM = 0;
    tripSavedM = 0;
    tripSeeded = true;
    gpsTripM = 0;
    prefs.putULong("tripM", 0);
    bleReply("OK trip 0");
  } else if (cmd == "TEMP") {                        // CAL|TEMP|85.0  (angka termometer)
    String a = field(s, 2);
    a.replace(',', '.');
    float actual = a.toFloat();
    if (!tempValid || actual < 0.0f || actual > 150.0f) { bleReply("ERR nilai/sensor"); return; }
    float off = actual - tempRawC;
    if (fabsf(off) > 30.0f) { bleReply("ERR offset>30 cek sensor"); return; }
    tempOffset = off;
    prefs.putFloat("tOff", tempOffset);
    tempC = actual;
    bleReply("OK off=" + String(tempOffset, 1));
  } else if (cmd == "TRESET") {
    tempOffset = 0;
    prefs.putFloat("tOff", 0);
    bleReply("OK reset off=0.0");
  } else {
    bleReply("ERR perintah");
  }
}

// ---------------- Proses pesan ----------------
void handleMessage(String s) {
  s = asciiOnly(s);
  if (!s.startsWith("MAPSICON") && !s.startsWith("GPS")) Serial.println("RX: " + s);

  if (s == "MAPS_END") {
    mapsReset();
    if (screen == SC_MAPS && navMode != 1) goBase();
    dirty = true;
    return;
  }
  if (s == "WA_CLEAR") {
    if (screen == SC_WA) goBase();
    waCount = 0;
    dirty = true;
    return;
  }

  String type = field(s, 0);
  if (type == "GPS") {
    // Data HP selalu disimpan untuk layar perbandingan
    phoneSpeed = field(s, 1).toInt();
    phoneLastMs = millis();
    String a = field(s, 3), n = field(s, 4), c = field(s, 5);
    phoneAcc  = a.length() ? a.toFloat() : -1;
    phoneSats = n.length() ? n.toInt() : -1;
    phoneCn0  = c.length() ? c.toInt() : 0;
    if (!localGpsActive()) {                       // GPS lokal (NEO-6M) prioritas; GPS HP hanya cadangan
      gpsSpeed = phoneSpeed;
      gpsTripM = field(s, 2).toInt();
      gpsLastMs = millis();
    }
  } else if (type == "CFG") {
    handleCfg(s);
  } else if (type == "CAL") {
    handleCal(s);
  } else if (type == "FAN") {
    handleFan(s);
  } else if (type == "WA") {
    waName = field(s, 1);
    waBody = field(s, 2);
    bool again = (screen == SC_WA && millis() < screenUntil);
    waCount = again ? waCount + 1 : 1;
    screen = SC_WA;
    screenUntil = millis() + waPopupMs;
    dirty = true;
  } else if (type == "MAPS") {
    mTitle = field(s, 1);
    mText  = field(s, 2);
    mSub   = field(s, 3);
    mapsActive = true;
    lastMapsMs = millis();
    progressUpdate(mTitle, mText);
    if (navMode == 1) { if (screen == SC_MAPS) dirty = true; }   // layar navigasi penuh: cukup perbarui isi
    else              { mapsUpdate(); dirty = true; }            // mode speedometer / perbandingan: popup
  } else if (type == "MAPSICON") {
    int idx = field(s, 1).toInt();
    int total = field(s, 2).toInt();
    String hex = field(s, 3);
    if (total != ICON_CHUNKS || idx < 0 || idx >= total || (int)hex.length() != ICON_CHUNK * 2) {
      Serial.printf("  ICON potongan tidak valid idx=%d total=%d len=%d\n", idx, total, (int)hex.length());
      return;
    }
    if (idx == 0) iconMask = 0;
    for (int i = 0; i < ICON_CHUNK; i++) {
      iconTmp[idx * ICON_CHUNK + i] = (hexNib(hex[2 * i]) << 4) | hexNib(hex[2 * i + 1]);
    }
    iconMask |= (1u << idx);
    if (iconMask == (1u << ICON_CHUNKS) - 1) {
      memcpy(iconBuf, iconTmp, ICON_BYTES);
      iconValid = true;
      iconMask = 0;
      if (screen == SC_MAPS) dirty = true;
      Serial.println("  ICON lengkap, ikon belok diperbarui");
    }
  } else {
    Serial.println("  Tipe tidak dikenal (WA MAPS GPS CFG CAL FAN)");
  }
}

void serialDebug() {
  static char buf[192];
  static size_t len = 0;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (len) { buf[len] = 0; handleMessage(String(buf)); len = 0; }
    } else if (len < sizeof(buf) - 1) {
      buf[len++] = c;
    }
  }
}

void printStatus() {
  Serial.printf("STATUS: BLE=%s | mode=%s | layar=%s | MAPS=%s | IKON=%s | GPS=%s | uptime=%lu ms\n",
                bleConnected ? "ON" : "OFF",
                navMode == 1 ? "NAVIGASI" : (navMode == 2 ? "GPS-CMP" : "SPEEDO"),
                screen == SC_DASH ? "DASHBOARD" : (screen == SC_WA ? "WA" : (screen == SC_GPS ? "GPSCMP" : "MAPS")),
                mapsActive ? "ADA" : "-",
                iconValid ? "ADA" : "-",
                gpsFresh() ? "ADA" : "-",
                millis());
  int tracked, avg;
  gpsSignalStats(tracked, avg);
  Serial.printf("GPS NEO: char=%lu | sat=%lu | fix=%s | kec=%d km/h | trip=%.0f m | sinyal=%d dB (%d sat)\n",
                (unsigned long)gps.charsProcessed(),
                (unsigned long)gps.satellites.value(),
                localGpsActive() ? "YA" : "TIDAK",
                gpsSpeed, localTripM, avg, tracked);
  if (gps.charsProcessed() < 10 && millis() > 10000)
    Serial.println("  [!] Belum ada data dari NEO-6M: cek kabel TX/RX (harus disilang) dan baud 9600");
  Serial.printf("SUHU: %s %.1f C (mentah %.1f, offset %.1f) | kipas=%s relay=%s on=%d off=%d\n",
                tempValid ? "OK" : "SENSOR?", tempC, tempRawC, tempOffset,
                fanEnabled ? "AKTIF" : "OFF", relayOn ? "NYALA" : "MATI", fanOnC, fanOffC);
}

// ---------------- Setup & loop ----------------
void setup() {
  pinMode(PIN_RELAY, OUTPUT);                 // relay harus mati lebih dulu saat booting
  digitalWrite(PIN_RELAY, RELAY_ACTIVE_HIGH ? LOW : HIGH);

  Serial.begin(115200);
                 // jangan menahan program kalau tidak ada PC (hapus baris ini kalau error di core lama)
  pinMode(BTN_MODE_PIN, INPUT_PULLUP);
  Serial.println("\n=== WA-NOTIF v8 C3+OLED siap (speedometer / navigasi penuh / perbandingan GPS + suhu & relay kipas) ===");

  randomSeed(esp_random());

  prefs.begin("dash", false);
  navMode     = prefs.getUChar("mode", 0);
  if (navMode > 2) navMode = 0;
  waPopupMs   = constrain(prefs.getUChar("waS", 10), 2, 60) * 1000UL;
  mapsPopupMs = constrain(prefs.getUChar("mpS", 10), 2, 60) * 1000UL;
  voltCal     = prefs.getFloat("vCal", 1.0f);
  tempOffset  = prefs.getFloat("tOff", 0.0f);
  fanEnabled  = prefs.getBool("fanEn", false);
  fanOnC      = constrain(prefs.getUChar("fanOn", 95), 40, 130);
  fanOffC     = constrain(prefs.getUChar("fanOf", 88), 30, 128);
  if (fanOffC > fanOnC - 2) fanOffC = fanOnC - 2;
  tripSavedM  = (long)prefs.getULong("tripM", 0);
  localTripM  = (double)tripSavedM;
  if (tripSavedM > 0) gpsTripM = tripSavedM;     // tampilkan trip tersimpan sebelum GPS fix
  if (PIN_VOLT >= 0) { pinMode(PIN_VOLT, INPUT); analogSetPinAttenuation(PIN_VOLT, ADC_11db); }

#if TEMP_SENSOR == 1
  ds.begin();
  ds.setResolution(10);
  ds.setWaitForConversion(false);
  ds.requestTemperatures();
#else
  pinMode(PIN_TEMP, INPUT);
  analogSetPinAttenuation(PIN_TEMP, ADC_11db);
#endif

  Serial1.setRxBufferSize(1024);                 // buffer GPS lebih lega (harus sebelum begin)
  Serial1.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);

  // Daftarkan field GSV (PRN dan SNR untuk 4 satelit per kalimat)
  const int prnTerm[4] = {4, 8, 12, 16};
  const int snrTerm[4] = {7, 11, 15, 19};
  for (int i = 0; i < 4; i++) {
    gsvPrn[i].begin(gps, "GPGSV", prnTerm[i]);
    gsvSnr[i].begin(gps, "GPGSV", snrTerm[i]);
  }

  u8g2.setBusClock(400000);
  u8g2.begin();
  u8g2.setFontPosTop();                          // koordinat Y teks = tepi atas huruf
  u8g2.setFontMode(1);                           // transparan
  u8g2.clearBuffer();
  u8g2.sendBuffer();

  simLastUpdate = 0;
  updateTemp();
  updateDashboard();
  goBase();                                      // langsung ke layar utama sesuai mode tersimpan
  render();

  msgQueue = xQueueCreate(12, sizeof(Msg));

  NimBLEDevice::init(DEVICE_NAME);
  NimBLEDevice::setMTU(185);
  NimBLEServer* server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerCb());
  NimBLEService* svc = server->createService(SERVICE_UUID);
  NimBLECharacteristic* ch = svc->createCharacteristic(
      CHAR_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  ch->setCallbacks(new CharCb());
  txChar = svc->createCharacteristic(TX_UUID, NIMBLE_PROPERTY::NOTIFY);
  svc->start();

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->setName(DEVICE_NAME);
  adv->enableScanResponse(true);
  adv->start();
}

void loop() {
  checkModeButton();
  serialDebug();
  readLocalGps();
  Msg m;
  while (xQueueReceive(msgQueue, &m, 0) == pdTRUE) handleMessage(String(m.s));

  static uint32_t lastStatus = 0;
  if (millis() - lastStatus >= 5000) {
    lastStatus = millis();
    printStatus();
  }

  if (connectedShown != bleConnected) {
    connectedShown = bleConnected;
    if (!bleConnected) {                      // HP putus -> data Maps tidak valid lagi
      mapsReset();
      if (screen == SC_MAPS && navMode != 1) goBase();
      dirty = true;
    }
  }

  // Tanpa data Maps terlalu lama -> navigasi dianggap selesai
  if (mapsActive && millis() - lastMapsMs > NAV_TIMEOUT_MS) {
    mapsReset();
    if (screen == SC_MAPS && navMode != 1) goBase();
    dirty = true;
  }

  // Popup habis -> kembali ke layar utama sesuai mode
  if (screen != baseScreen() && (int32_t)(millis() - screenUntil) >= 0) goBase();

  // Layar perbandingan disegarkan 2x per detik
  static uint32_t lastCmpRefresh = 0;
  if (screen == SC_GPS && millis() - lastCmpRefresh >= 500) {
    lastCmpRefresh = millis();
    dirty = true;
  }

  saveTripIfNeeded();
  updateTemp();
  updateFan();
  updateDashboard();
  if (dirty) render();

  delay(15);
}
