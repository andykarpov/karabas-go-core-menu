// A fake ESP8266 for the host builds (host.c, test_http.c): AT 1.7.6 in the passive receive mode as
// seen on the bench (2026-12-04), karabas.uk:80 (dl. too) and Mirror 1 (port 8095) serving the files
// of a directory as /dl/cores/<file> (FAKE_CDN_DOWN, FAKE_MIRROR1_DOWN: that host does not connect; karabas.uk itself is
// kept for test_http),
// the data in random pieces with +IPD / CLOSED lines between the replies.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fake_mirror.h"

const char *fake_mirror_dir;
uint32_t *fake_mirror_clock;             // the ms counter of the host build (a connect takes 8 s)
static int baud = 115200;       // AT+UART_CUR
static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245 + 12345; return (seed >> 16) & 0x7fff; }

static uint8_t out[1 << 16];            // to the CPU
static uint32_t out_n, out_at;
static uint8_t *resp;                   // the HTTP response the server sent
static uint32_t resp_n, resp_at;        // resp_at: handed to the CPU so far
static int connected, closed_said, send_left;
static char reqbuf[512];
static int req_n;
static char host_hdr[80];                // the Host: the request must have (the host, :port if not 80)
static int cdn;                          // dl.karabas.uk: the long head of Cloudflare (683..733 bytes seen 2026-12-12)

static void say(const void *d, uint32_t n) {
  if (out_n - out_at + n > sizeof(out)) { printf("fake ESP: output overflow\n"); exit(1); }
  if (out_at == out_n) out_at = out_n = 0;
  memcpy(out + out_n, d, n);
  out_n += n;
}
static void says(const char *s) { say(s, strlen(s)); }

uint8_t *fake_mirror_read(const char *name, uint32_t *n) {
  char p[512];
  snprintf(p, sizeof(p), "%s/%s", fake_mirror_dir, name);
  FILE *f = fopen(p, "rb");
  if (!f) return 0;
  fseek(f, 0, SEEK_END);
  long len = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *b = malloc(len + 1);
  if (fread(b, 1, len, f) != (size_t) len) { fclose(f); free(b); return 0; }
  fclose(f);
  *n = (uint32_t) len;
  return b;
}

// the server: a GET of /dl/cores/<name>, with Range: bytes=N-
static void serve(void) {
  char path[256] = "";
  unsigned long from = 0;
  sscanf(reqbuf, "GET %255s", path);
  char *qs = strchr(path, '?');
  if (qs) *qs = 0;                                  // ?v=<sha>: for the cache of the CDN only
  char *r = strstr(reqbuf, "Range: bytes=");
  if (r) from = strtoul(r + 13, 0, 10);
  uint32_t n = 0;
  if (!strstr(reqbuf, host_hdr)) { printf("fake ESP: the request has no%s", host_hdr); exit(1); }
  uint8_t *f = !strncmp(path, "/dl/cores/", 10) ? fake_mirror_read(path + 10, &n) : 0;
  char h[2048], cf[1280] = "";
  int hl;
  free(resp);
  if (cdn) { // the headers of Cloudflare, Report-To made longer (its URL varies): the head > 1 KB
    int k = snprintf(cf, sizeof(cf), "Server: cloudflare\r\nNel: {\"report_to\":\"cf-nel\",\"success_fraction\":0.0,\"max_age\":604800}\r\n"
                     "Report-To: {\"group\":\"cf-nel\",\"max_age\":604800,\"endpoints\":[{\"url\":\"https://a.nel.cloudflare.com/report/v4?s=");
    for (int i = 0; i < 600; i++) cf[k++] = "abcdefghijklmnopqrstuvwxyz0123456789%"[rnd() % 37];
    snprintf(cf + k, sizeof(cf) - k, "\"}]}\r\nCF-RAY: a68d84b57987c2b4-VIE\r\nalt-svc: h3=\":443\"; ma=86400\r\n");
  }
  if (!f) {
    hl = snprintf(h, sizeof(h), "HTTP/1.1 404 Not Found\r\nServer: nginx\r\nContent-Length: 9\r\nConnection: close\r\n\r\nNot found");
    resp = malloc(hl); memcpy(resp, h, hl); resp_n = hl;
  } else {
    if (from > n) from = n;
    if (r) hl = snprintf(h, sizeof(h), "HTTP/1.1 206 Partial Content\r\nServer: nginx/1.18.0 (Ubuntu)\r\nContent-Type: application/octet-stream\r\n"
                         "Content-Length: %lu\r\nContent-Range: bytes %lu-%lu/%lu\r\n%sConnection: close\r\n\r\n",
                         (unsigned long) (n - from), from, (unsigned long) n - 1, (unsigned long) n, cf);
    else hl = snprintf(h, sizeof(h), "HTTP/1.1 200 OK\r\nServer: nginx/1.18.0 (Ubuntu)\r\nContent-Length: %lu\r\n%sConnection: close\r\n\r\n", (unsigned long) n, cf);
    resp = malloc(hl + n - from);
    memcpy(resp, h, hl);
    memcpy(resp + hl, f + from, n - from);
    resp_n = hl + n - from;
    free(f);
  }
  resp_at = 0;
  closed_said = 0;
}

// an AT command of the TCP part: 1 if it is one
int fake_mirror_baud(void) { return baud; }

int fake_mirror_at(const char *c) {
  if (!strcmp(c, "AT+CIPRECVMODE=1") || !strcmp(c, "AT")) { says("\r\nOK\r\n"); return 1; }
  if (!strncmp(c, "AT+UART_CUR=", 12)) { says("\r\nOK\r\n"); baud = atoi(c + 12); return 1; }
  if (!strcmp(c, "AT+CIPCLOSE")) { says(connected ? "CLOSED\r\n\r\nOK\r\n" : "\r\nERROR\r\n"); connected = 0; return 1; }
  if (!strncmp(c, "AT+CIPSTART=", 12)) {
    static const struct { const char *cmd, *host, *down; } srv[] = {
      { "AT+CIPSTART=\"TCP\",\"karabas.uk\",80", "karabas.uk", 0 },
      { "AT+CIPSTART=\"TCP\",\"dl.karabas.uk\",80", "dl.karabas.uk", "FAKE_CDN_DOWN" },
      { "AT+CIPSTART=\"TCP\",\"sentinelprime.crazedns.ru\",8095", "sentinelprime.crazedns.ru:8095", "FAKE_MIRROR1_DOWN" },
      { "AT+CIPSTART=\"TCP\",\"83.69.2.63\",8095", "83.69.2.63:8095", 0 },
    };
    for (unsigned i = 0; i < sizeof(srv) / sizeof(srv[0]); i++) {
      if (strcmp(c, srv[i].cmd)) continue;
      if (srv[i].down && getenv(srv[i].down)) { says("\r\nERROR\r\nCLOSED\r\n"); return 1; }
      if (fake_mirror_clock) *fake_mirror_clock += 8000;
      snprintf(host_hdr, sizeof(host_hdr), "\r\nHost: %s\r\n", srv[i].host);
      cdn = !strcmp(srv[i].host, "dl.karabas.uk");
      connected = 1;
      says("CONNECT\r\n\r\nOK\r\n");
      return 1;
    }
    printf("fake ESP: no such server: %s\n", c);
    says("\r\nERROR\r\nCLOSED\r\n");
    return 1;
  }
  if (!strncmp(c, "AT+CIPSEND=", 11)) { send_left = atoi(c + 11); req_n = 0; says("\r\nOK\r\n> "); return 1; }
  if (!strncmp(c, "AT+CIPRECVDATA=", 15)) {
    uint32_t max = (uint32_t) atoi(c + 15), left = resp_n - resp_at;
    if (rnd() % 4 == 0) says("\r\n+IPD,1440\r\n");          // noise between the replies
    if (!left) { says("\r\nERROR\r\n"); return 1; }
    uint32_t n = 1 + rnd() % max;                            // the module gives what it has
    if (n > left) n = left;
    char h[40];
    snprintf(h, sizeof(h), "\r\n+CIPRECVDATA,%lu:", (unsigned long) n);
    says(h);
    say(resp + resp_at, n);
    resp_at += n;
    says("\r\nOK\r\n");
    if (resp_at == resp_n && !closed_said) { says("\r\n+IPD,0\r\nCLOSED\r\n"); closed_said = 1; connected = 0; }
    return 1;
  }
  return 0;
}

int fake_mirror_sending(void) { return send_left > 0; }

// a byte of the request after CIPSEND
void fake_mirror_tx(uint8_t c) {
  reqbuf[req_n++] = (char) c;
  if (--send_left == 0) { reqbuf[req_n] = 0; says("\r\nRecv bytes\r\n\r\nSEND OK\r\n"); serve(); }
}

int fake_mirror_rx(void) { return out_at < out_n ? out[out_at++] : -1; }
