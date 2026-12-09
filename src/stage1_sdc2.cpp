#include <errno.h>
#include <lwip/sockets.h>
#include <string.h>
#include <unistd.h>
#include <esp_attr.h>
#include <esp_event.h>
#include <esp_flash.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_private/cache_utils.h>
#include <esp_rom_spiflash.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>
#include <nvs_flash.h>
#include "part_table_bin.h"

static constexpr uint32_t PART_TABLE_ADDR = 0x8000;
static constexpr uint32_t OTA_DATA_ADDR   = 0xe000;
static constexpr uint32_t APP0_ADDR       = 0x10000;
static constexpr uint32_t MAX_APP_SIZE    = 0x150000;
static constexpr uint32_t STAGING_ADDR    = 0x200000;
static constexpr uint32_t SPIFFS_ADDR     = 0x2b0000;
static constexpr uint32_t SECTOR_SIZE     = 0x1000;

static uint32_t s_erased_to = STAGING_ADDR;
static char s_err[128] = {0};

DRAM_ATTR static uint8_t s_part_buf[SECTOR_SIZE];
DRAM_ATTR static uint32_t s_sector_buf[SECTOR_SIZE / sizeof(uint32_t)];

static bool erase_staging_to(uint32_t end_addr) {
  uint32_t aligned = (end_addr + SECTOR_SIZE - 1) & ~(SECTOR_SIZE - 1);
  if (aligned <= s_erased_to) return true;
  esp_err_t err = esp_flash_erase_region(nullptr, s_erased_to, aligned - s_erased_to);
  if (err != ESP_OK) {
    snprintf(s_err, sizeof(s_err), "E1 err=0x%x addr=0x%x len=0x%x", err, s_erased_to, aligned - s_erased_to);
    return false;
  }
  s_erased_to = aligned;
  return true;
}

extern "C" __attribute__((noinline)) IRAM_ATTR void commit_and_reboot(uint32_t image_size) {
  spi_flash_disable_interrupts_caches_and_other_cpu();

  uint32_t sectors = (image_size + SECTOR_SIZE - 1) / SECTOR_SIZE;
  for (uint32_t s = 0; s < sectors; s++) {
    uint32_t off = s * SECTOR_SIZE;
    esp_rom_spiflash_read(STAGING_ADDR + off, s_sector_buf, SECTOR_SIZE);
    esp_rom_spiflash_erase_sector((APP0_ADDR + off) / SECTOR_SIZE);
    esp_rom_spiflash_write(APP0_ADDR + off, s_sector_buf, SECTOR_SIZE);
  }

  esp_rom_spiflash_erase_sector(PART_TABLE_ADDR / SECTOR_SIZE);
  esp_rom_spiflash_write(PART_TABLE_ADDR, reinterpret_cast<const uint32_t*>(s_part_buf), SECTOR_SIZE);

  esp_rom_spiflash_erase_sector(OTA_DATA_ADDR / SECTOR_SIZE);
  esp_rom_spiflash_erase_sector((OTA_DATA_ADDR + SECTOR_SIZE) / SECTOR_SIZE);

  // Clear LittleFS superblock sectors so Stage 2 sees unformatted flash instead of staging data.
  esp_rom_spiflash_erase_sector(SPIFFS_ADDR / SECTOR_SIZE);
  esp_rom_spiflash_erase_sector((SPIFFS_ADDR + SECTOR_SIZE) / SECTOR_SIZE);

  esp_rom_software_reset_system();
  for (;;) {}
}

static void send_resp(int fd, const char* status, const char* ctype, const char* body) {
  char hdr[256];
  int blen = static_cast<int>(strlen(body));
  int hlen = snprintf(hdr, sizeof(hdr),
      "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
      status, ctype, blen);
  send(fd, hdr, hlen, 0);
  send(fd, body, blen, 0);
}

static void drain_and_close(int fd, const char* status, const char* msg) {
  static char dump[512];
  for (int i = 0; i < 64; i++) {
    int n = recv(fd, dump, sizeof(dump), MSG_DONTWAIT);
    if (n <= 0) break;
  }
  send_resp(fd, status, "text/plain", msg);
  close(fd);
}

static void handle_client(int fd) {
  char req[1024];
  int rlen = 0;
  char* hdr_end = nullptr;
  while (rlen < static_cast<int>(sizeof(req)) - 1) {
    int n = recv(fd, req + rlen, static_cast<int>(sizeof(req)) - 1 - rlen, 0);
    if (n <= 0) {
      close(fd);
      return;
    }
    rlen += n;
    req[rlen] = '\0';
    hdr_end = strstr(req, "\r\n\r\n");
    if (hdr_end) break;
  }
  if (!hdr_end) {
    close(fd);
    return;
  }

  if (strncmp(req, "GET / ", 6) == 0) {
    static const char html[] =
        "<!doctype html><html><body><input id=f type=file><button onclick=u()>Flash</button><pre id=o></pre>"
        "<script>async function u(){let f=document.getElementById('f').files[0];if(!f)return;"
        "document.getElementById('o').textContent='Uploading...';"
        "let r=await fetch('/flash',{method:'POST',body:f});"
        "document.getElementById('o').textContent=await r.text();}</script></body></html>";
    send_resp(fd, "200 OK", "text/html", html);
    close(fd);
    return;
  }

  if (strncmp(req, "POST /flash ", 12) != 0) {
    send_resp(fd, "404 Not Found", "text/plain", "Not found");
    close(fd);
    return;
  }

  int content_len = 0;
  char* cl = strcasestr(req, "Content-Length:");
  if (cl) content_len = atoi(cl + 15);
  if (content_len <= 0x1000 || static_cast<uint32_t>(content_len) > MAX_APP_SIZE) {
    drain_and_close(fd, "400 Bad Request", "Bad length");
    return;
  }
  if (part_table_bin_len == 0 || part_table_bin_len > SECTOR_SIZE) {
    drain_and_close(fd, "500 Internal Server Error", "Bad embedded partition table");
    return;
  }

  if (strcasestr(req, "Expect: 100-continue") != nullptr) {
    static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
    send(fd, cont, sizeof(cont) - 1, 0);
  }

  s_erased_to = STAGING_ADDR;
  s_err[0] = '\0';

  char* body_start = hdr_end + 4;
  int pre_len = rlen - static_cast<int>(body_start - req);
  static uint8_t buf[2048];
  int remaining = content_len;
  uint32_t written = 0;
  bool first = true;

  while (remaining > 0) {
    int chunk = remaining < static_cast<int>(sizeof(buf)) ? remaining : static_cast<int>(sizeof(buf));
    int take_pre = 0;
    if (pre_len > 0) {
      take_pre = pre_len < chunk ? pre_len : chunk;
      memcpy(buf, body_start, take_pre);
      body_start += take_pre;
      pre_len -= take_pre;
    }
    int got = take_pre;
    while (got < chunk) {
      int n = recv(fd, reinterpret_cast<char*>(buf + got), chunk - got, 0);
      if (n <= 0) {
        snprintf(s_err, sizeof(s_err), "R1 n=%d errno=%d written=%u", n, errno, written);
        drain_and_close(fd, "400 Bad Request", s_err);
        return;
      }
      got += n;
    }
    if (first) {
      first = false;
      if (got < 2 || buf[0] != 0xE9) {
        snprintf(s_err, sizeof(s_err), "M1 magic=0x%02x", got > 0 ? buf[0] : 0);
        drain_and_close(fd, "400 Bad Request", s_err);
        return;
      }
    }
    if (!erase_staging_to(STAGING_ADDR + written + static_cast<uint32_t>(got))) {
      drain_and_close(fd, "400 Bad Request", s_err);
      return;
    }
    esp_err_t werr = esp_flash_write(nullptr, buf, STAGING_ADDR + written, static_cast<uint32_t>(got));
    if (werr != ESP_OK) {
      snprintf(s_err, sizeof(s_err), "W1 err=0x%x addr=0x%x", werr, STAGING_ADDR + written);
      drain_and_close(fd, "400 Bad Request", s_err);
      return;
    }
    written += static_cast<uint32_t>(got);
    remaining -= got;
  }

  char msg[96];
  snprintf(msg, sizeof(msg), "OK %u bytes staged, committing to app0 and rebooting...", written);
  send_resp(fd, "200 OK", "text/plain", msg);
  close(fd);
  vTaskDelay(pdMS_TO_TICKS(300));

  memset(s_part_buf, 0xFF, sizeof(s_part_buf));
  memcpy(s_part_buf, part_table_bin, part_table_bin_len);

  esp_wifi_stop();
  esp_task_wdt_deinit();
  commit_and_reboot(written);
}

static void http_task(void*) {
  int srv = socket(AF_INET, SOCK_STREAM, 0);
  int opt = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(80);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  listen(srv, 4);
  for (;;) {
    int cli = accept(srv, nullptr, nullptr);
    if (cli >= 0) {
      struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
      setsockopt(cli, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
      handle_client(cli);
    }
  }
}

extern "C" void app_main(void) {
  esp_ota_mark_app_valid_cancel_rollback();

  esp_err_t nvs_err = nvs_flash_init();
  if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }
  esp_netif_init();
  esp_event_loop_create_default();
  esp_netif_create_default_wifi_ap();

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  esp_wifi_init(&cfg);

  wifi_config_t ap_cfg = {};
  const char* ssid = "SmartClock-Stage1";
  memcpy(ap_cfg.ap.ssid, ssid, strlen(ssid));
  ap_cfg.ap.ssid_len = strlen(ssid);
  ap_cfg.ap.channel = 1;
  ap_cfg.ap.max_connection = 2;
  ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

  esp_wifi_set_mode(WIFI_MODE_AP);
  esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
  esp_wifi_start();

  xTaskCreate(http_task, "http", 8192, nullptr, 5, nullptr);
}
