// JSON-lines control protocol shared by USB serial (Web Serial) and BLE UART (Web Bluetooth).
// Device -> page lines always start with '{'; log lines never do.
#include <NimBLEDevice.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <mbedtls/base64.h>
#include <freertos/stream_buffer.h>
#include "core.h"

#define SVC_UUID "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define RX_UUID  "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define TX_UUID  "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

enum Port { P_SERIAL, P_BLE };
static NimBLECharacteristic* txChr;
static volatile bool bleConnected = false;
static volatile bool stateDirty = false;
static StreamBufferHandle_t bleRx;
static String serialLine, bleLine;
static File upload;
static size_t uploadSize = 0, uploadGot = 0;
static uint32_t uploadCrc = 0;   // running CRC-32 of the bytes written so far

// Standard CRC-32 (zlib/IEEE: poly 0xEDB88320, init 0xFFFFFFFF, final xor). Pass 0 to start;
// feed the previous result to continue: crc32(crc32(0, a), b) == crc32(0, a+b).
static uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n) {
  static uint32_t table[256];
  if (!table[1]) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
  }
  crc = ~crc;
  while (n--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

static uint32_t fileCrc(const char* path) {
  File f = LittleFS.open(path, "r");
  if (!f) return 0;
  static uint8_t buf[2048];
  uint32_t crc = 0;
  int n;
  while ((n = f.read(buf, sizeof buf)) > 0) crc = crc32(crc, buf, n);
  return crc;
}

struct RxCb : NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c) override {
    std::string v = c->getValue();
    xStreamBufferSend(bleRx, v.data(), v.size(), pdMS_TO_TICKS(50));
  }
};
struct SrvCb : NimBLEServerCallbacks {
  void onConnect(NimBLEServer*) override { bleConnected = true; stateDirty = true; }
  void onDisconnect(NimBLEServer*) override { bleConnected = false; NimBLEDevice::startAdvertising(); }
};

static void send(Port p, const String& s) {
  if (p == P_SERIAL) { Serial.println(s); return; }
  if (!bleConnected) return;
  String line = s + "\n";
  for (size_t i = 0; i < line.length(); i += 180) {
    size_t n = min((size_t)180, line.length() - i);
    txChr->setValue((const uint8_t*)line.c_str() + i, n);
    txChr->notify();
    delay(4);
  }
}

static String stateJson() {
  JsonDocument d;
  d["type"] = "state";
  JsonArray a = d["apps"].to<JsonArray>();
  for (int i = 0; i < APP_COUNT; i++) a.add(APPS[i]->name());
  d["active"] = activeApp();
  d["egg"] = eggActive();
  d["wifi"] = wifiStatus();
  d["ssid"] = prefs.getString("ssid", "");
  d["mac"] = WiFi.macAddress();
  d["rot"] = prefs.getUChar("rot", DEFAULT_ROT);
  d["fx"] = prefs.getUChar("fx", 0);
  d["sx"] = shiftX;
  d["sy"] = shiftY;
  d["url"] = prefs.getString("url", DEFAULT_URL);
  d["lat"] = prefs.getFloat("lat", DEFAULT_LAT);
  d["lon"] = prefs.getFloat("lon", DEFAULT_LON);
  d["evn"] = prefs.getString("evn", "TXT");
  d["evt"] = prefs.getString("evt", "");
  d["art"] = prefs.getString("art", "txt");
  d["artSt"] = concertStatus();
  d["timeOk"] = timeValid();
  if (weather.ok) {
    d["wT"] = weather.tempF;
    d["wWind"] = weather.windMph;
    d["wText"] = weatherText(weather.code);
    d["wCode"] = weather.code;
  }
  bool hasGif = LittleFS.exists(GIF_PATH);
  d["gif"] = hasGif ? (int)LittleFS.open(GIF_PATH).size() : 0;
  d["gifSum"] = hasGif ? prefs.getUInt("gsum", 0) : 0u;   // CRC-32 of the stored GIF
  d["fsTotal"] = (int)LittleFS.totalBytes();
  d["fsUsed"] = (int)LittleFS.usedBytes();
  d["fsFree"] = (int)(LittleFS.totalBytes() - LittleFS.usedBytes());
  d["fsMargin"] = FS_RESERVE_BYTES;
  d["gifMax"] = GIF_MAX_BYTES;
  String s; serializeJson(d, s);
  return s;
}

void linkBroadcastState() { stateDirty = true; }

static String reply(const char* type, const char* msg, long n = -1) {
  JsonDocument d; d["type"] = type; d["msg"] = msg; if (n >= 0) d["n"] = n;
  String s; serializeJson(d, s); return s;
}

static void handle(Port p, String& line) {
  JsonDocument d;
  if (deserializeJson(d, line)) { send(p, reply("err", "bad json")); return; }
  String cmd = d["cmd"] | "";

  if (cmd == "info") { send(p, stateJson()); return; }
  if (cmd == "app") { switchApp(d["i"] | 0); send(p, stateJson()); return; }
  if (cmd == "gg") { eggShow(d["on"] | true); send(p, stateJson()); return; }   // easter egg on/off
  if (cmd == "qr") { showQr(); send(p, reply("ok", "qr")); return; }
  if (cmd == "align") { showAlign(); send(p, reply("ok", "align")); return; }
  if (cmd == "shift") {   // live nudge from the page; shows the alignment pattern
    setShift(d["x"] | shiftX, d["y"] | shiftY);
    send(p, stateJson());
    return;
  }
  if (cmd == "i2c_diag") { extern void imuDiag(); imuDiag(); return; }
  if (cmd == "imu_stream") { imuSetStream(d["on"] | false); return; }   // no reply: keeps the stream clean

  if (cmd == "wifi") {
    prefs.putString("ssid", d["ssid"] | "");
    prefs.putString("pass", d["pass"] | "");
    prefs.putString("euser", d["euser"] | "");
    prefs.putString("eid", d["eid"] | "");
    netReconnect();
    send(p, reply("ok", "wifi saved"));
    return;
  }

  if (cmd == "cfg") {
    if (d["lat"].is<float>()) prefs.putFloat("lat", d["lat"]);
    if (d["lon"].is<float>()) prefs.putFloat("lon", d["lon"]);
    if (d["url"].is<const char*>()) prefs.putString("url", d["url"].as<const char*>());
    if (d["evn"].is<const char*>()) prefs.putString("evn", d["evn"].as<const char*>());
    if (d["evt"].is<const char*>()) prefs.putString("evt", d["evt"].as<const char*>());
    if (d["art"].is<const char*>()) { prefs.putString("art", d["art"].as<const char*>()); concertRefresh(); }
    if (d["fx"].is<int>()) prefs.putUChar("fx", d["fx"].as<int>() & 7);
    if (d["rot"].is<int>()) { prefs.putUChar("rot", d["rot"].as<int>() & 7); setRotationCfg(d["rot"].as<int>()); }
    APPS[activeApp()]->forceRedraw();
    send(p, stateJson());
    return;
  }

  if (cmd == "gif_begin") {
    uploadSize = d["size"] | 0;
    char msg[96];
    if (!uploadSize) { send(p, reply("err", "Empty file")); return; }
    if (uploadSize > GIF_MAX_BYTES) {
      snprintf(msg, sizeof msg, "GIF is %u KB; the limit is %u KB", (unsigned)(uploadSize / 1024), GIF_MAX_BYTES / 1024);
      send(p, reply("err", msg));
      return;
    }
    if (upload) { upload.close(); LittleFS.remove("/gif.tmp"); }
    size_t freeB = LittleFS.totalBytes() - LittleFS.usedBytes();
    size_t oldGif = LittleFS.exists(GIF_PATH) ? LittleFS.open(GIF_PATH).size() : 0;
    if (uploadSize + FS_RESERVE_BYTES > freeB + oldGif) {   // won't fit even after replacing the old GIF
      snprintf(msg, sizeof msg, "Not enough storage: needs %u KB, %u KB available",
               (unsigned)((uploadSize + FS_RESERVE_BYTES) / 1024), (unsigned)((freeB + oldGif) / 1024));
      send(p, reply("err", msg));
      return;
    }
    if (uploadSize + FS_RESERVE_BYTES > freeB) {   // fits only once the old GIF is gone
      gifUnload();
      LittleFS.remove(GIF_PATH);
      prefs.remove("gsum");
    }
    upload = LittleFS.open("/gif.tmp", "w");
    uploadGot = 0;
    uploadCrc = 0;
    send(p, upload ? reply("ack", "begin", 0) : reply("err", "fs"));
    return;
  }
  if (cmd == "gif_chunk") {
    const char* b64 = d["d"] | "";
    size_t inLen = strlen(b64), outLen = 0;
    static uint8_t buf[3072];
    if (!upload || mbedtls_base64_decode(buf, sizeof buf, &outLen, (const uint8_t*)b64, inLen) != 0 ||
        upload.write(buf, outLen) != outLen) {
      send(p, reply("err", "chunk"));
      return;
    }
    uploadGot += outLen;
    uploadCrc = crc32(uploadCrc, buf, outLen);
    if (uploadGot > uploadSize) {   // sender lied about the size; stop before it fills the disk
      upload.close(); LittleFS.remove("/gif.tmp");
      send(p, reply("err", "upload larger than announced"));
      return;
    }
    send(p, reply("ack", "chunk", uploadGot));
    return;
  }
  if (cmd == "gif_end") {
    if (!upload) { send(p, reply("err", "no upload")); return; }
    upload.close();
    if (uploadGot != uploadSize) { LittleFS.remove("/gif.tmp"); send(p, reply("err", "size mismatch")); return; }
    prefs.remove("gsum");   // if power fails before the new sum is saved, boot recomputes it
    LittleFS.remove(GIF_PATH);
    LittleFS.rename("/gif.tmp", GIF_PATH);
    prefs.putUInt("gsum", uploadCrc);
    gifReload();
    send(p, reply("ok", "gif saved", uploadGot));
    stateDirty = true;
    return;
  }
  if (cmd == "gif_delete") {
    gifUnload();
    LittleFS.remove(GIF_PATH);
    prefs.remove("gsum");
    gifReload();
    send(p, reply("ok", "gif deleted"));
    stateDirty = true;
    return;
  }
  if (cmd == "gif_get") {   // page downloads the stored GIF, one requested chunk at a time
    long off = d["off"] | -1L;
    long len = d["len"] | 3072L;
    if (len > 3072) len = 3072;
    File f = LittleFS.open(GIF_PATH, "r");
    if (!f) { send(p, reply("err", "no gif")); return; }
    long size = (long)f.size();
    if (off < 0 || off >= size || len <= 0) { send(p, reply("err", "bad offset")); return; }
    static uint8_t raw[3072];
    if (!f.seek(off)) { send(p, reply("err", "seek")); return; }
    int n = f.read(raw, min(len, size - off));
    f.close();
    if (n <= 0) { send(p, reply("err", "read")); return; }
    static uint8_t b64[4100];   // base64 of 3072 bytes = 4096 chars + NUL
    size_t olen = 0;
    if (mbedtls_base64_encode(b64, sizeof b64, &olen, raw, n) != 0) { send(p, reply("err", "encode")); return; }
    String s;
    s.reserve(olen + 96);
    char head[80];
    snprintf(head, sizeof head, "{\"type\":\"gifdata\",\"off\":%ld,\"size\":%ld,\"d\":\"", off, size);
    s += head;
    s += (const char*)b64;   // mbedtls NUL-terminates the output
    s += "\"}";
    send(p, s);
    return;
  }
  send(p, reply("err", "unknown cmd"));
}

static void feed(Port p, String& buf, char c) {
  if (c == '\n') { buf.trim(); if (buf.length()) handle(p, buf); buf = ""; }
  else if (buf.length() < 6000) buf += c;
}

void linkBegin() {
  bleRx = xStreamBufferCreate(8192, 1);
  serialLine.reserve(4096);
  bleLine.reserve(4096);
  if (LittleFS.exists(GIF_PATH) && !prefs.isKey("gsum")) {   // e.g. GIF uploaded by older firmware
    uint32_t c = fileCrc(GIF_PATH);
    prefs.putUInt("gsum", c);
    Serial.printf("GIF checksum %08lx\n", (unsigned long)c);
  }
  NimBLEDevice::init(BLE_NAME);
  NimBLEDevice::setMTU(247);
  NimBLEServer* srv = NimBLEDevice::createServer();
  srv->setCallbacks(new SrvCb);
  NimBLEService* svc = srv->createService(SVC_UUID);
  NimBLECharacteristic* rx = svc->createCharacteristic(RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR, 512);
  rx->setCallbacks(new RxCb);
  txChr = svc->createCharacteristic(TX_UUID, NIMBLE_PROPERTY::NOTIFY);
  svc->start();
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(SVC_UUID);
  adv->setScanResponse(true);
  adv->start();
}

void linkPoll() {
  int budget = 4096;
  while (Serial.available() && budget--) feed(P_SERIAL, serialLine, (char)Serial.read());
  uint8_t tmp[256];
  size_t n;
  while ((n = xStreamBufferReceive(bleRx, tmp, sizeof tmp, 0)) > 0)
    for (size_t i = 0; i < n; i++) feed(P_BLE, bleLine, (char)tmp[i]);
  if (stateDirty) {
    stateDirty = false;
    String s = stateJson();
    send(P_SERIAL, s);
    send(P_BLE, s);
  }
}
