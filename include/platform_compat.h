#pragma once
#include <Arduino.h>
#include <LittleFS.h>

#ifdef ESP32
  #include <WiFi.h>
  #include <WebServer.h>
  #include <HTTPClient.h>
  #include <ESPmDNS.h>
  #include <Update.h>
  #include <esp_system.h>
  #include <esp_mac.h>
  #include <esp_partition.h>

  using PlatformWebServer = WebServer;
  #ifndef ENC_TYPE_NONE
    #define ENC_TYPE_NONE WIFI_AUTH_OPEN
  #endif
  #ifndef SPI_FLASH_SEC_SIZE
    #define SPI_FLASH_SEC_SIZE 4096
  #endif

  inline uint32_t platformChipId() {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    return (uint32_t(mac[3]) << 16) | (uint32_t(mac[4]) << 8) | uint32_t(mac[5]);
  }

  inline uint32_t platformRandom() {
    return esp_random();
  }

  inline void platformInitBacklight(uint8_t pin) {
    pinMode(pin, OUTPUT);
    analogWriteResolution(pin, 10);
  }

  inline bool platformLittleFsBegin() {
    // Scrub unformatted non-0xFF debris (e.g. from Stage 1 OTA staging) so LittleFS
    // fails cleanly instead of tripping the single-core 300 ms Interrupt WDT.
    const esp_partition_t* part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
    if (part && part->size >= 8192) {
      uint8_t hdr0[16] = {};
      if (esp_partition_read(part, 0, hdr0, sizeof(hdr0)) == ESP_OK) {
        bool allFf = true;
        for (size_t i = 0; i < sizeof(hdr0); ++i) {
          if (hdr0[i] != 0xff) { allFf = false; break; }
        }
        bool hasMagic0 = (memcmp(hdr0 + 8, "littlefs", 8) == 0);
        if (!allFf && !hasMagic0) {
          uint8_t hdr1[16] = {};
          bool hasMagic1 = (esp_partition_read(part, 4096, hdr1, sizeof(hdr1)) == ESP_OK &&
                            memcmp(hdr1 + 8, "littlefs", 8) == 0);
          if (!hasMagic1) {
            esp_partition_erase_range(part, 0, 8192);
          }
        }
      }
    }
    return LittleFS.begin(false);
  }

  inline void platformFsInfo(size_t& total, size_t& used) {
    total = LittleFS.totalBytes();
    used = LittleFS.usedBytes();
  }

  class PlatformDir {
    File root_;
    File cur_;
    String name_;
    bool isFile_ = false;
    size_t size_ = 0;
  public:
    explicit PlatformDir(const char* path) {
      if (LittleFS.exists(path)) root_ = LittleFS.open(path);
    }
    bool next() {
      if (cur_) cur_.close();
      if (!root_ || !root_.isDirectory()) return false;
      cur_ = root_.openNextFile();
      if (!cur_) return false;
      isFile_ = !cur_.isDirectory();
      size_ = isFile_ ? cur_.size() : 0;
      const char* raw = cur_.name();
      const char* slash = raw ? strrchr(raw, '/') : nullptr;
      name_ = slash ? String(slash + 1) : String(raw ? raw : "");
      return true;
    }
    bool isFile() const { return isFile_; }
    String fileName() const { return name_; }
    size_t fileSize() const { return size_; }
  };

  inline PlatformDir platformOpenDir(const char* path) {
    return PlatformDir(path);
  }

  inline bool platformIsPowerOnReset() {
    esp_reset_reason_t r = esp_reset_reason();
    return r == ESP_RST_POWERON || r == ESP_RST_EXT || r == ESP_RST_BROWNOUT;
  }

  inline const char* platformResetReason() {
    switch (esp_reset_reason()) {
      case ESP_RST_POWERON:   return "Power on";
      case ESP_RST_EXT:       return "External reset";
      case ESP_RST_SW:        return "Software reset";
      case ESP_RST_PANIC:     return "Panic";
      case ESP_RST_INT_WDT:   return "Interrupt WDT";
      case ESP_RST_TASK_WDT:  return "Task WDT";
      case ESP_RST_WDT:       return "Watchdog";
      case ESP_RST_DEEPSLEEP: return "Deep sleep";
      case ESP_RST_BROWNOUT:  return "Brownout";
      default:                return "Unknown";
    }
  }

  inline void platformMdnsUpdate() {}

  template <typename T>
  inline bool platformEepromEnd(T& eeprom) {
    bool ok = eeprom.commit();
    eeprom.end();
    return ok;
  }
#else
  #include <ESP8266WiFi.h>
  #include <ESP8266WebServer.h>
  #include <ESP8266HTTPClient.h>
  #include <ESP8266mDNS.h>
  #include <Updater.h>

  using PlatformWebServer = ESP8266WebServer;

  inline uint32_t platformChipId() {
    return ESP.getChipId();
  }

  inline uint32_t platformRandom() {
    return ESP.random();
  }

  inline void platformInitBacklight(uint8_t pin) {
    pinMode(pin, OUTPUT);
    analogWriteRange(1023);
  }

  inline bool platformLittleFsBegin() {
    LittleFS.setConfig(LittleFSConfig(false));
    return LittleFS.begin();
  }

  inline void platformFsInfo(size_t& total, size_t& used) {
    FSInfo fs;
    LittleFS.info(fs);
    total = fs.totalBytes;
    used = fs.usedBytes;
  }

  using PlatformDir = Dir;

  inline PlatformDir platformOpenDir(const char* path) {
    return LittleFS.openDir(path);
  }

  inline bool platformIsPowerOnReset() {
    const rst_info* reset = ESP.getResetInfoPtr();
    return reset && (reset->reason == REASON_DEFAULT_RST || reset->reason == REASON_EXT_SYS_RST);
  }

  inline String platformResetReason() {
    return ESP.getResetReason();
  }

  inline void platformMdnsUpdate() {
    MDNS.update();
  }

  template <typename T>
  inline bool platformEepromEnd(T& eeprom) {
    return eeprom.end();
  }
#endif
