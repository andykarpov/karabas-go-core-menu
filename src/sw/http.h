// HTTP/1.1 GET over the ESP8266 (AT 1.7, one TCP connection, passive receive mode), polled from the
// main loop: the core updates from a mirror of karabas.uk (plain HTTP: the module has no TLS).
#pragma once
#include <stdint.h>

enum { HTTP_IDLE, HTTP_BUSY, HTTP_DONE, HTTP_ERROR };

// the body as it comes, in pieces (data of the response with the status 200 / 206 only)
typedef void (*http_sink)(const uint8_t *data, uint32_t n);

// GET http://<host>:<port><path>; from > 0 asks the bytes from there on (Range: a broken download goes on)
void http_get(const char *host, int port, const char *path, uint32_t from, http_sink sink);
int http_poll(void);
// a mirror address typed by the user: [http://]host[:port][/path]; the path ends with '/' (path_def
// when none). host: letters, digits, '.', '-' (it goes into the quotes of AT+CIPSTART), at most
// HTTP_HOST_MAX chars; the path at most HTTP_PATH_MAX. Returns 0 when it is good, else the reason
#define HTTP_HOST_MAX 39
#define HTTP_PATH_MAX 39
const char *http_url_parse(const char *url, const char *path_def, char *host, int *port, char *path);             // HTTP_BUSY until DONE or ERROR
void http_cancel(void);          // the connection closed, IDLE
const char *http_error(void);    // the reason of HTTP_ERROR
int http_status(void);           // the status code of the response, 0 none yet
uint32_t http_length(void);      // the body bytes of the response (Content-Length), 0 unknown yet
uint32_t http_got(void);         // the body bytes given to the sink

// the counters of the receive (the speed of Setup > Updates): AT+CIPRECVDATA sent, the ones that found
// no data (ERROR), the ms spent waiting after those; reset by http_stats_clear
typedef struct { uint32_t asks, empty, wait_ms; } http_stats_t;
extern http_stats_t http_stats;
void http_stats_clear(void);
