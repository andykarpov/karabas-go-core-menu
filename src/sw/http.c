// HTTP GET over the ESP8266 (http.h).
//
// The AT steps (checked on AT 1.7.6.0 of the bench, 2026-12-04): AT+CIPRECVMODE=1 (passive: the
// module keeps the data until it is asked; not saved in its flash), AT+CIPSTART="TCP",<host>,<port>
// (CONNECT, OK; ~8 s, the name lookup), AT+CIPSEND=<n> (OK, then "> " without a line end), the
// request, "SEND OK". Then AT+CIPRECVDATA=<max> again and again: "+CIPRECVDATA,<len>:" and len raw
// bytes, then OK. "+IPD,<n>" lines (data waiting) and "CLOSED" (the server closed: what it sent can
// still be read) come between the replies; with nothing left the reply is ERROR. The end of the
// body is Content-Length, not CLOSED.
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include "http.h"
#include "esp.h"
#include "mmio.h"
#include "ui.h"

enum { S_IDLE, S_MODE, S_CLOSE0, S_START, S_PROMPT, S_SENT, S_RECV, S_CLOSE, S_DONE, S_ERROR };

#define RECV_MAX 1024            // asked of AT+CIPRECVDATA at once: a reply fits the 2048 rx fifo of esp8266.vhd
#define START_MS 25000           // a connect takes ~8 s (the DNS of the module)
#define STALL_MS 20000           // no data for this long: the download stops
#define RETRY_MS 20              // asked again after an ERROR of CIPRECVDATA (no data yet), or at once on +IPD

static uint8_t step = S_IDLE;
static const char *err;
static char req[256];
static int req_len;
static char start_cmd[80];
static http_sink sink;
static uint32_t timer, stall;

// the parse of the raw stream
static char lb[48];              // the line so far (longer lines are cut: only the short ones matter)
static uint8_t lb_n;
static uint32_t data_left;       // raw bytes of a +CIPRECVDATA still to come
static uint8_t got_ok, got_error, got_prompt, closed, connected, send_ok, ipd;
http_stats_t http_stats;
static uint32_t wait_from;

void http_stats_clear(void) { memset(&http_stats, 0, sizeof(http_stats)); }

// the response; its head is taken a line at a time: only the status line and Content-Length matter,
// the rest of a long line is dropped. The whole head was kept in 768 bytes before; Cloudflare's head is
// 680..740 bytes (its Report-To line ~270, varies; a proxy on the way may add more), a user saw
// "Bad response from the server" on dl.karabas.uk 2026-12-12: most likely a head over 768.
#define HEAD_MAX 16384           // a head longer than this is not HTTP
static char hdr[64];
static uint8_t hdr_n;
static uint16_t head_n, head_line;
static uint8_t in_body;
static int status;
static uint32_t length, got, wait_until;
static uint8_t has_length;

#define STR_(x) #x
#define STR(x) STR_(x)
static const char recv_cmd[] = "AT+CIPRECVDATA=" STR(RECV_MAX);

static void fail(const char *why) {
  err = why;
  step = S_ERROR;
  dbg_puts("http: ");
  dbg_puts(why);
  dbg_puts("\n");
}

// a command; the input before it is dropped, but while receiving (a line after the OK, such as
// CLOSED, may be in the ring still)
static void send_cmd(const char *cmd) {
  if (step != S_RECV) { esp_flush_input(); lb_n = 0; data_left = 0; }
  got_ok = got_error = got_prompt = 0;
  esp_write(cmd, strlen(cmd));
  esp_write("\r\n", 2);
  timer = R_MS;
}

// the next piece asked of the module
static void ask(void) {
  ipd = 0;
  http_stats.asks++;
  send_cmd(recv_cmd);
}

// a line of the head (cut to the size of hdr): the status line first, then Content-Length
static void head_line_end(void) {
  hdr[hdr_n] = 0;
  if (!head_line++) { if (!strncmp(hdr, "HTTP/1.", 7)) status = atoi(hdr + 9); }
  else if (!strncasecmp(hdr, "Content-Length:", 15)) { length = strtoul(hdr + 15, 0, 10); has_length = 1; }
  hdr_n = 0;
}

static void body(const uint8_t *d, uint32_t n) {
  while (n && !in_body) {
    char c = (char) *d++;
    n--;
    if (++head_n > HEAD_MAX) { fail("Bad response from the server (head)"); return; }
    if (c == '\r') continue;
    if (c != '\n') { if (hdr_n < sizeof(hdr) - 1) hdr[hdr_n++] = c; continue; }
    if (hdr_n) { head_line_end(); continue; }
    in_body = 1;                           // the empty line: the end of the head
    if (status != 200 && status != 206) { fail(status == 404 ? "Not on the server (404)" : "Server error"); return; }
    if (!has_length) { fail("Bad response from the server (no length)"); return; }
  }
  if (!n || step == S_ERROR) return;
  if (got + n > length) n = length - got;
  if (sink && n) sink(d, n);
  got += n;
}

static void line_end(void) {
  lb[lb_n] = 0;
  if (!strcmp(lb, "OK")) got_ok = 1;
  else if (!strcmp(lb, "ERROR") || !strcmp(lb, "FAIL") || !strncmp(lb, "+CME ERROR", 10)) got_error = 1;
  else if (!strcmp(lb, "SEND OK")) send_ok = 1;
  else if (!strcmp(lb, "CLOSED") || !strcmp(lb, "0,CLOSED")) closed = 1;
  else if (!strcmp(lb, "CONNECT") || !strcmp(lb, "ALREADY CONNECTED")) connected = 1;
  else if (!strncmp(lb, "+IPD,", 5)) ipd = 1;                   // the module has data again
  lb_n = 0;
}

// the bytes of the ESP: lines, and the raw data of +CIPRECVDATA,<len>:
static void pump(void) {
  uint8_t chunk[64];
  for (int k = 0; k < 64; k++) {
    if (data_left) {
      int n = 0, c;
      while (n < (int) sizeof(chunk) && (uint32_t) n < data_left && (c = esp_getc()) >= 0) chunk[n++] = (uint8_t) c;
      if (!n) return;
      data_left -= n;
      body(chunk, n);
      stall = R_MS;
      continue;
    }
    int c = esp_getc();
    if (c < 0) return;
    if (c == '\n') { line_end(); continue; }
    if (c == '\r') continue;
    if (c == '>' && lb_n == 0) { got_prompt = 1; continue; }   // the prompt of CIPSEND
    if (lb_n < sizeof(lb) - 1) lb[lb_n++] = (char) c;
    if (c == ':' && lb_n > 13 && !strncmp(lb, "+CIPRECVDATA,", 13)) {
      lb[lb_n] = 0;
      data_left = strtoul(lb + 13, 0, 10);
      lb_n = 0;
    }
  }
}

const char *http_url_parse(const char *url, const char *path_def, char *host, int *port, char *path) {
  const char *p = url;
  while (*p == ' ') p++;
  if (!*p) return "No address";
  if (!strncasecmp(p, "https://", 8)) return "HTTPS is not supported: use http://";
  if (!strncasecmp(p, "http://", 7)) p += 7;
  else if (strstr(p, "://")) return "Only http:// addresses";
  int n = 0;
  while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-') {
    if (n >= HTTP_HOST_MAX) return "The host name is too long";
    host[n++] = *p++;
  }
  host[n] = 0;
  if (!n) return "No host name";
  *port = 80;
  if (*p == ':') {
    p++;
    long v = 0;
    int d = 0;
    while (*p >= '0' && *p <= '9' && d < 6) { v = v * 10 + (*p++ - '0'); d++; }
    if (!d || v < 1 || v > 65535) return "Bad port";
    *port = (int) v;
  }
  const char *e = p + strlen(p);
  while (e > p && e[-1] == ' ') e--;             // the spaces at the end
  if (e == p || (e == p + 1 && *p == '/')) { p = path_def; e = p + strlen(p); }
  if (*p != '/') return "Bad address";
  n = 0;
  for (; p < e; p++) {
    if (*p <= ' ' || *p > '~' || *p == '"' || *p == '?' || *p == '#') return "Bad character in the path";
    if (n >= HTTP_PATH_MAX - 1) return "The path is too long";
    path[n++] = *p;
  }
  if (path[n - 1] != '/') path[n++] = '/';
  path[n] = 0;
  return 0;
}

void http_get(const char *host, int port, const char *path, uint32_t from, http_sink to) {
  req_len = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s", path, host);
  if (port != 80) req_len += snprintf(req + req_len, sizeof(req) - req_len, ":%d", port);
  req_len += snprintf(req + req_len, sizeof(req) - req_len, "\r\n");
  if (from) req_len += snprintf(req + req_len, sizeof(req) - req_len, "Range: bytes=%lu-\r\n", (unsigned long) from);
  req_len += snprintf(req + req_len, sizeof(req) - req_len, "Connection: close\r\n\r\n");
  if (req_len >= (int) sizeof(req)) { fail("Bad address"); return; }   // the parts are limited: never
  snprintf(start_cmd, sizeof(start_cmd), "AT+CIPSTART=\"TCP\",\"%s\",%d", host, port);
  sink = to;
  err = 0;
  hdr_n = 0; head_n = 0; head_line = 0; in_body = 0; status = 0; length = 0; got = 0; has_length = 0;
  closed = connected = send_ok = ipd = 0;
  step = S_MODE;
  send_cmd("AT+CIPRECVMODE=1");
}

void http_cancel(void) {
  if (step != S_IDLE && step != S_DONE && step != S_ERROR) send_cmd("AT+CIPCLOSE");
  step = S_IDLE;
}

int http_poll(void) {
  pump();
  uint32_t dt = R_MS - timer;
  switch (step) {
    case S_IDLE: return HTTP_IDLE;
    case S_DONE: return HTTP_DONE;
    case S_ERROR: return HTTP_ERROR;
    case S_MODE:
      if (got_ok) { step = S_CLOSE0; send_cmd("AT+CIPCLOSE"); }   // a connection left over, if any
      else if (got_error || dt > 2000) fail("The ESP8266 does not answer");
      break;
    case S_CLOSE0:
      if (got_ok || got_error || dt > 2000) { step = S_START; connected = 0; closed = 0; send_cmd(start_cmd); }
      break;
    case S_START:
      if (got_ok && connected) {
        char cmd[24];
        snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%d", req_len);
        step = S_PROMPT;
        send_cmd(cmd);
      } else if (got_error || closed || dt > START_MS) fail("Cannot connect to the server");
      break;
    case S_PROMPT:
      if (got_prompt) { send_ok = 0; esp_write(req, req_len); step = S_SENT; timer = R_MS; }
      else if (got_error || dt > 3000) fail("Cannot send the request");
      break;
    case S_SENT:
      if (send_ok) { step = S_RECV; stall = R_MS; wait_until = 0; ask(); }
      else if (got_error || dt > 10000) fail("Cannot send the request");
      break;
    case S_RECV:
      if (in_body && has_length && got >= length) { step = S_CLOSE; send_cmd("AT+CIPCLOSE"); break; }
      if (data_left) break;
      if (got_ok) ask();
      else if (got_error) {
        if (closed) { fail("The server closed the connection"); break; }
        got_error = 0;
        http_stats.empty++;
        wait_from = R_MS;
        wait_until = R_MS + RETRY_MS;
      } else if (wait_until && (ipd || (int32_t) (R_MS - wait_until) >= 0)) {
        wait_until = 0;
        http_stats.wait_ms += R_MS - wait_from;
        ask();
      }
      if (R_MS - stall > STALL_MS) fail("No data from the server");
      break;
    case S_CLOSE:
      if (got_ok || got_error || dt > 2000) step = S_DONE;
      break;
  }
  return step == S_DONE ? HTTP_DONE : step == S_ERROR ? HTTP_ERROR : HTTP_BUSY;
}

const char *http_error(void) { return err ? err : ""; }
int http_status(void) { return status; }
uint32_t http_length(void) { return length; }
uint32_t http_got(void) { return got; }
