// The ESP8266 from the menu CPU (esp.h).
#include <string.h>
#include <stdio.h>
#include "esp.h"
#include "mmio.h"
#include "ui.h"
#include "esp_at_parse.h"

#ifdef HOST
int host_esp_rx(void);           // host/host.c: a fake ESP
void host_esp_tx(uint8_t c);
static int hw_rx(void) { return host_esp_rx(); }
static void hw_tx(uint8_t c) { host_esp_tx(c); }
#else
static int hw_rx(void) { uint32_t v = R_ESP; return (v & 0x100) ? (int) (v & 0xff) : -1; }
static void hw_tx(uint8_t c) { R_ESP = c; }
#endif

#define RING 4096
static uint8_t ring[RING];
static uint32_t head = 0, tail = 0;
static int owned = 0, fast = 0, probed = 0;
static int at_wait(const char *cmd, uint32_t ms);

static void set_own(void) { R_ESP_OWN = (uint32_t) (owned | (fast << 1)); }

static void pause_ms(uint32_t ms) { uint32_t t = R_MS; while (R_MS - t < ms) esp_pump(); }

// AT+UART_CUR (not saved in the module: 115200 again after its reset). The ESP answers OK at the old
// baud, then switches; the uart of the FPGA follows. 1 when the ESP answers AT at the new baud.
static int switch_baud(int to_fast) {
  int ok = at_wait(to_fast ? "AT+UART_CUR=921600,8,1,0,0" : "AT+UART_CUR=115200,8,1,0,0", 1000) == ESP_AT_OK;
  pause_ms(5);
  if (ok) { fast = to_fast; set_own(); }
  pause_ms(5);
  esp_flush_input();
  return ok && at_wait("AT", 500) == ESP_AT_OK;
}

void esp_own(int on) {
  if (!on && owned && fast) switch_baud(0);   // the MCU and the other cores talk to it at 115200
  owned = on;
  set_own();
  head = tail = 0;
  // a menu that stopped while the ESP was at 921600 (a reset, a core switch in the middle of a
  // download): the first take after the start finds it there and sets it back
  if (on && !probed) {
    probed = 1;
    if (at_wait("AT", 300) != ESP_AT_OK) {
      fast = 1; set_own(); pause_ms(2); esp_flush_input();
      if (at_wait("AT", 300) == ESP_AT_OK) { dbg_puts("ESP: found at 921600, back to 115200\n"); switch_baud(0); }
      fast = 0; set_own();
    }
  }
}

int esp_fast(int on) {
  if (!owned) esp_own(1);
  if (on == fast) return 1;
  pause_ms(50);                  // the reply of a command before (CIPCLOSE) is not taken for this OK
  esp_flush_input();
  if (switch_baud(on)) return 1;
  // no answer at the new baud: back to 115200 both ways
  if (fast) { switch_baud(0); }
  fast = 0; set_own();
  return 0;
}

int esp_is_fast(void) { return fast; }

void esp_pump(void) {
  if (!owned) return;
  for (int n = 0; n < 64; n++) {
    int c = hw_rx();
    if (c < 0) break;
    if (head - tail < RING) ring[head++ % RING] = (uint8_t) c;
  }
}

static int esp_read(void) { esp_pump(); return head != tail ? ring[tail++ % RING] : -1; }

int esp_getc(void) { return esp_read(); }

void esp_write(const void *data, uint32_t n) {
  const uint8_t *p = data;
  if (!owned) esp_own(1);
  while (n--) hw_tx(*p++);
}

void esp_flush_input(void) { esp_pump(); tail = head; }

static void esp_print(const char *s) {
  // the 256 bytes of the fifo of esp8266.vhd: a command is shorter
  while (*s) hw_tx((uint8_t) *s++);
}

// ---- AT (firmware periph/esp_at.c) ----

static uint8_t state = ESP_AT_IDLE;
static esp_at_line_cb line_cb;
static uint32_t timeout, timer;
static char line[160];           // a longer line is cut
static uint8_t line_len;

static void log_line(const char *dir, const char *s) {
  char b[200];
  snprintf(b, sizeof(b), "ESP %s %s\n", dir, s);
  dbg_puts(b);
}

void esp_at_start(const char *cmd, uint32_t timeout_ms, esp_at_line_cb on_line) {
  if (!owned) esp_own(1);
  esp_pump();
  tail = head;                   // what the ESP sent before is dropped
  line_len = 0;
  line_cb = on_line;
  timeout = timeout_ms;
  timer = R_MS;
  state = ESP_AT_BUSY;
  log_line(">>", strncmp(cmd, "AT+CWJAP=", 9) == 0 ? "AT+CWJAP=..." : cmd);   // the password stays out of the log
  esp_print(cmd);
  esp_print("\r\n");
}

static void on_line(void) {
  line[line_len] = 0;
  line_len = 0;
  if (!line[0]) return;
  log_line("<<", line);
  switch (kg_esp_line(line)) {
    case KG_ESP_LINE_OK: state = ESP_AT_OK; break;
    case KG_ESP_LINE_ERROR: state = ESP_AT_ERROR; break;
    default: if (line_cb) line_cb(line);
  }
}

static int at_wait(const char *cmd, uint32_t ms) {
  esp_at_start(cmd, ms, 0);
  uint8_t st;
  while ((st = esp_at_poll()) == ESP_AT_BUSY) {}
  return st;
}

uint8_t esp_at_poll(void) {
  int c;
  while (state == ESP_AT_BUSY && (c = esp_read()) >= 0) {
    if (c == '\r' || c == '\n') on_line();
    else if (c && line_len < sizeof(line) - 1) line[line_len++] = (char) c;
  }
  if (state == ESP_AT_BUSY && R_MS - timer >= timeout) { dbg_puts("ESP: timeout\n"); state = ESP_AT_TIMEOUT; }
  return state;
}
