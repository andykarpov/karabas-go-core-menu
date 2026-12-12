// The host test of http.c and sha256.c: a fake ESP8266 (AT 1.7.6 in the passive receive mode, as
// seen on the bench 2026-12-04) serving the files of a directory as karabas.uk:80, the data in
// random pieces with +IPD / CLOSED lines between the replies; the downloads checked against the
// files and their sha256 against the sha256 of index.txt.
//   host/test_http.sh <dir of the mirror files: index.txt and some .kg>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../http.h"
#include "../sha256.h"
#include "../esp.h"
#include "fake_mirror.h"

static uint32_t regs[0x1000];
static uint32_t now_ms = 1000;
static int errors = 0;

volatile uint32_t *host_reg(uint32_t off) {
  static uint32_t tmp;
  if (off == 0x1c) { tmp = now_ms++; return &tmp; }
  return &regs[off / 4];
}
void dbg_puts(const char *s) { if (getenv("HTTP_LOG")) fputs(s, stdout); }

// ---- the fake ESP: the TCP part of fake_mirror.c ----
static char cmd[256];
static int cmd_n;
void host_esp_tx(uint8_t c) {
  if (fake_mirror_sending()) { fake_mirror_tx(c); return; }
  if (c == '\n') {
    cmd[cmd_n] = 0;
    if (cmd_n && cmd[cmd_n - 1] == '\r') cmd[cmd_n - 1] = 0;
    cmd_n = 0;
    if (!fake_mirror_at(cmd)) printf("fake ESP: unknown %s\n", cmd);
    return;
  }
  if (cmd_n < (int) sizeof(cmd) - 1) cmd[cmd_n++] = (char) c;
}
int host_esp_rx(void) { return fake_mirror_rx(); }

// ---- the downloads ----
static uint8_t *got;
static uint32_t got_n;
static void sink(const uint8_t *d, uint32_t n) { memcpy(got + got_n, d, n); got_n += n; }

static const char *srv_host = "karabas.uk";
static int srv_port = 80;

static int download(const char *name, uint32_t from, uint32_t cap) {
  char path[128];
  snprintf(path, sizeof(path), "/dl/cores/%s", name);
  free(got);
  got = malloc(cap + 1);
  got_n = 0;
  http_get(srv_host, srv_port, path, from, sink);
  int st;
  for (long i = 0; (st = http_poll()) == HTTP_BUSY; i++) {
    now_ms++;
    if (i > 50000000) { printf("%s: hangs\n", name); return HTTP_ERROR; }
  }
  return st;
}

int main(int argc, char **argv) {
  if (argc < 2) { printf("usage: test_http <dir>\n"); return 2; }
  fake_mirror_dir = argv[1];
  fake_mirror_clock = &now_ms;
  // SHA-256 vectors (FIPS 180-2)
  struct { const char *in, *hex; } v[] = {
    { "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
    { "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
    { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
  };
  for (unsigned i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
    sha256_t s; uint8_t d[32]; char hex[65];
    sha256_init(&s);
    for (const char *p = v[i].in; *p; p++) sha256_update(&s, p, 1);   // a byte at a time
    sha256_final(&s, d); sha256_hex(d, hex);
    if (strcmp(hex, v[i].hex)) { printf("sha256 vector %u: %s\n", i, hex); errors++; }
  }
  { // a million 'a'
    sha256_t s; uint8_t d[32]; char hex[65], a[1000];
    memset(a, 'a', sizeof(a));
    sha256_init(&s);
    for (int i = 0; i < 1000; i++) sha256_update(&s, a, sizeof(a));
    sha256_final(&s, d); sha256_hex(d, hex);
    if (strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0")) { printf("sha256 1M a: %s\n", hex); errors++; }
  }

  esp_own(1);
  if (download("index.txt", 0, 1 << 20) != HTTP_DONE) { printf("index.txt: %s\n", http_error()); return 1; }
  uint32_t n;
  uint8_t *ref = fake_mirror_read("index.txt", &n);
  if (got_n != n || memcmp(got, ref, n)) { printf("index.txt differs\n"); errors++; }
  printf("index.txt: %lu bytes, status %d\n", (unsigned long) got_n, http_status());
  char *idx = malloc(got_n + 1);
  memcpy(idx, got, got_n);
  idx[got_n] = 0;
  free(ref);

  // every .kg of the index that is in the directory: whole, then from the middle
  int files = 0;
  for (char *line = strtok(idx, "\n"); line; line = strtok(0, "\n")) {
    char file[64], id[64], build[16], mask[8], sha[65];
    unsigned long size;
    if (sscanf(line, "core\t%63[^\t]\t%63[^\t]\t%15[^\t]\t%7[^\t]\t%lu\t%64[^\t]", file, id, build, mask, &size, sha) != 6) continue;
    uint32_t fn;
    uint8_t *f = fake_mirror_read(file, &fn);
    if (!f) continue;
    free(f);
    files++;
    if (download(file, 0, size) != HTTP_DONE) { printf("%s: %s\n", file, http_error()); errors++; continue; }
    sha256_t s; uint8_t d[32]; char hex[65];
    sha256_init(&s); sha256_update(&s, got, got_n); sha256_final(&s, d); sha256_hex(d, hex);
    if (got_n != size || strcmp(hex, sha)) { printf("%s: %lu bytes, sha256 %s\n", file, (unsigned long) got_n, hex); errors++; }
    uint8_t *whole = malloc(got_n);
    memcpy(whole, got, got_n);
    uint32_t from = size / 3;
    if (download(file, from, size) != HTTP_DONE || http_status() != 206 || got_n != size - from || memcmp(got, whole + from, got_n)) {
      printf("%s: the range from %lu is wrong (%d, %lu bytes)\n", file, (unsigned long) from, http_status(), (unsigned long) got_n); errors++;
    }
    free(whole);
    printf("%s: %lu bytes, sha256 ok, range ok\n", file, (unsigned long) size);
  }
  if (!files) { printf("no .kg of the index in %s\n", fake_mirror_dir); errors++; }
  if (download("nothere.kg", 0, 100) != HTTP_ERROR || http_status() != 404) { printf("404 not reported\n"); errors++; }
  // Mirror 1: another port (Host: with it), the index and a range of it
  srv_host = "sentinelprime.crazedns.ru"; srv_port = 8095;
  if (download("index.txt", 0, 1 << 20) != HTTP_DONE || got_n != n) { printf("Mirror 1 index.txt: %s\n", http_error()); errors++; }
  else if (download("index.txt", 100, 1 << 20) != HTTP_DONE || http_status() != 206 || got_n != n - 100) { printf("Mirror 1 range: %d\n", http_status()); errors++; }
  else printf("Mirror 1 (port 8095): index.txt and a range ok\n");
  // the CDN: a head of more than 1 KB (Cloudflare's Report-To made longer; the whole head was kept in 768 bytes before 2026-12-12)
  srv_host = "dl.karabas.uk"; srv_port = 80;
  ref = fake_mirror_read("index.txt", &n);
  if (download("index.txt", 0, 1 << 20) != HTTP_DONE || got_n != n || memcmp(got, ref, n)) { printf("CDN index.txt: %s\n", http_error()); errors++; }
  else if (download("index.txt", 100, 1 << 20) != HTTP_DONE || http_status() != 206 || got_n != n - 100 || memcmp(got, ref + 100, n - 100)) { printf("CDN range: %s\n", http_error()); errors++; }
  else printf("CDN (a long head): index.txt and a range ok\n");
  free(ref);
  srv_host = "83.69.2.63"; srv_port = 8095;
  if (download("index.txt", 0, 1 << 20) != HTTP_DONE || got_n != n) { printf("Mirror 2 index.txt: %s\n", http_error()); errors++; }
  else printf("Mirror 2 (an IP, port 8095): index.txt ok\n");
  { // the addresses of a custom mirror
    struct { const char *url, *host, *path; int port; int ok; } u[] = {
      { "http://83.69.2.63:8095", "83.69.2.63", "/dl/cores/", 8095, 1 },
      { "  example.com/mirror  ", "example.com", "/mirror/", 80, 1 },
      { "HTTP://a-b.example.com:80/x/y/", "a-b.example.com", "/x/y/", 80, 1 },
      { "host.net/", "host.net", "/dl/cores/", 80, 1 },
      { "https://example.com", 0, 0, 0, 0 }, { "ftp://example.com", 0, 0, 0, 0 }, { "", 0, 0, 0, 0 },
      { "http://", 0, 0, 0, 0 }, { "ex\"ample.com", 0, 0, 0, 0 }, { "example.com:0", 0, 0, 0, 0 },
      { "example.com:70000", 0, 0, 0, 0 }, { "example.com:", 0, 0, 0, 0 }, { "example.com/a b", 0, 0, 0, 0 },
      { "example.com/a?b", 0, 0, 0, 0 }, { "exa_mple.com", 0, 0, 0, 0 },
      { "example.com/0123456789012345678901234567890123456789", 0, 0, 0, 0 },
      { "a0123456789012345678901234567890123456789.com", 0, 0, 0, 0 },
    };
    int bad_urls = 0;
    for (unsigned i = 0; i < sizeof(u) / sizeof(u[0]); i++) {
      char h[HTTP_HOST_MAX + 1] = "", p[HTTP_PATH_MAX + 1] = "";
      int port = 0;
      const char *bad = http_url_parse(u[i].url, "/dl/cores/", h, &port, p);
      int good = u[i].ok ? !bad && !strcmp(h, u[i].host) && !strcmp(p, u[i].path) && port == u[i].port : bad != 0;
      if (!good) { printf("url '%s': %s -> %s %d %s\n", u[i].url, bad ? bad : "ok", h, port, p); bad_urls++; }
    }
    errors += bad_urls;
    if (!bad_urls) printf("custom mirror addresses ok\n");
  }
  printf("test_http: %d errors\n", errors);
  return errors != 0;
}
