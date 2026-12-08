// The core updates (update.h).
//
// The index (karabas-go-promo tools/sync.py MIRROR_FORMAT 3): tab separated lines,
//   core <file> <id> <build> <board mask, hex> <size> <sha256> <name> <group>
//   firmware <tag> <date>
//   fwimage <file> <board> <version> <size> <sha256>     (format 4)
// The installed builds: RPC CORES SCAN / ITEM (all the cores of this board on the card, boot.kg and
// the hidden ones too). A download goes to the firmware in blocks of 508 (RPC UPDATE WRITE) as it
// comes; a broken connection goes on from the byte it stopped at (Range), up to 3 times a file.
// The ticks are those of kgff (xdemax): all cores on, a core turned off is not kept up to date (its
// file name in karabas.ini [update_ignore] = 1, saved on Install and on leaving the page); the
// install takes the cores on that are not on the card or older there.
// The firmware (a fwimage line of the board, on a firmware with the slots of its bootloader: SYS
// INFO flags bit 0) is a row of the list, installed last: FW_BEGIN, WRITE, FW_APPLY (the firmware
// stages it into its flash slot B and the MCU starts again: the board with it).
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include "update.h"
#include "http.h"
#include "sha256.h"
#include "rpc.h"
#include "esp.h"
#include "mmio.h"
#include "settings.h"

enum { RPC_UPDATE = 5 };
enum { U_BEGIN = 0, U_WRITE = 1, U_COMMIT = 2, U_ABORT = 3, U_FW_BEGIN = 4, U_FW_APPLY = 5 };
#define FW_APPLY_MS 30000         // the image into the flash: ~50 ms a 4 KB sector
enum { P_NONE, P_INDEX, P_FILE };

#define INDEX_MAX 65536           // format 2: ~12 KB for 70 cores (2026-12-04)
#define BLOCK 508
#define TRIES 3
#define IGNORE "update_ignore"     // the karabas.ini section of the cores not kept up to date

static us_t us;
static uint8_t phase;
static char index_buf[INDEX_MAX + 1];
static uint32_t index_n;
static uint8_t block[BLOCK];
static uint32_t block_n, written;     // bytes in the block, bytes the firmware has
static uint32_t received;             // bytes of the file downloaded (sha256 over them)
static sha256_t sha;
static int tries, write_failed;
static char backup[32];               // backup_YYYY-MM-DD_HH-MM-SS of this run
static uint32_t t_speed, speed_from;
static int installed_any;             // cores written since the core list was read

// The mirrors: the same files under UPD_PATH (karabas-go-promo tools/sync.py), plain HTTP. Only the
// chosen one is asked (user 2026-12-08: no other mirror behind the user's back), its hosts in this
// order; the files come from the host that gave the index (its sha256 is of its files)
const char *const upd_mirror_names[UPD_MIRRORS] = { "karabas.uk", "Mirror 1" };
typedef struct { uint8_t mirror; uint16_t port; const char *host; } host_t;
static const host_t hosts[] = {
  { 0, 80, "dl.karabas.uk" },                  // through the Cloudflare CDN (~20 ms instead of ~250 to the server in the US)
  { 0, 80, "karabas.uk" },                     // the server itself: when the CDN does not answer
  { 1, 8095, "sentinelprime.crazedns.ru" },
};
#define HOSTS ((int) (sizeof(hosts) / sizeof(hosts[0])))
static uint8_t order[HOSTS];          // the hosts of the chosen mirror, in the order they are asked
static int hosts_n;
static int host_try;                  // the one of order[] asked / that gave the index
static const host_t *host;


const us_t *us_state(void) { return &us; }

static void fail(const char *why) {
  esp_fast(0);
  us.error = why;
  us.screen = US_ERROR;
  phase = P_NONE;
}

// ---- the check ----

static uint8_t index_cut;          // the index did not fit: an error, not a list without its last cores
static void index_sink(const uint8_t *d, uint32_t n) {
  if (index_n + n > INDEX_MAX) { n = INDEX_MAX - index_n; index_cut = 1; }
  memcpy(index_buf + index_n, d, n);
  index_n += n;
}

// a field of a tab separated line; returns the next field
static char *field(char *p, char *out, int max) {
  int i = 0;
  while (*p && *p != '\t') { if (i < max - 1) out[i++] = *p; p++; }
  out[i] = 0;
  return *p == '\t' ? p + 1 : p;
}

static void copy_str(char *dst, int max, const uint8_t **p, const uint8_t *end) {
  int i = 0;
  while (*p < end && **p) { if (i < max - 1) dst[i++] = (char) **p; (*p)++; }
  dst[i] = 0;
  if (*p < end) (*p)++;
}

// the builds of the cores on the card into the entries
static void installed(void) {
  uint8_t buf[RPC_MAX];
  uint16_t n;
  if (rpc_call(RPC_CORES, 0, 0, 0, buf, 2, &n, 3000) != RPC_OK || n < 2) return;
  int count = buf[0] | buf[1] << 8;
  for (int i = 0; i < count; i++) {
    uint8_t idx[2] = { (uint8_t) i, (uint8_t) (i >> 8) };
    if (rpc_call(RPC_CORES, 1, idx, 2, buf, sizeof(buf), &n, 1000) != RPC_OK) continue;
    const uint8_t *p = buf, *end = buf + n;
    char file[33], name[33], build[9];
    copy_str(file, sizeof(file), &p, end);
    copy_str(name, sizeof(name), &p, end);
    copy_str(build, sizeof(build), &p, end);
    for (int k = 0; k < us.n; k++)
      if (!strcasecmp(us.e[k].file, file)) strcpy(us.e[k].have, build);
  }
}

// boot.kg, then the firmware last (the menu, the board start again)
static int rank(const upd_entry_t *e) { return e->fw ? 2 : !strcasecmp(e->file, "boot.kg"); }

static int by_name(const void *a, const void *b) {
  const upd_entry_t *x = a, *y = b;
  if (rank(x) != rank(y)) return rank(x) - rank(y);
  return strcasecmp(x->name, y->name);
}

static void parse_index(int board) {
  us.n = 0;
  us.fw_new[0] = 0;
  us.fw_manual = 0;
  index_buf[index_n] = 0;
  for (char *line = index_buf; line && *line; ) {
    char *next = strchr(line, '\n');
    if (next) *next++ = 0;
    char kind[12], f[72];
    char *p = field(line, kind, sizeof(kind));
    if (!strcmp(kind, "firmware")) field(p, us.fw_new, sizeof(us.fw_new));
    else if (!strcmp(kind, "fwimage") && us.n < UPD_MAX) {
      upd_entry_t *e = &us.e[us.n];
      memset(e, 0, sizeof(*e));
      p = field(p, e->file, sizeof(e->file));
      p = field(p, f, sizeof(f));
      int for_board = atoi(f);
      p = field(p, e->build, sizeof(e->build));      // the version, its yymmddhh
      p = field(p, f, sizeof(f));
      e->size = strtoul(f, 0, 10);
      field(p, e->sha, sizeof(e->sha));
      if (for_board == board && e->size && strlen(e->sha) == 64) {
        if (!us.fw_slots) us.fw_manual = 1;
        else {
          strcpy(e->id, "firmware");
          strcpy(e->name, "Firmware (RP2040)");
          snprintf(e->have, sizeof(e->have), "%s", us.fw_have);
          e->fw = 1;
          us.n++;
        }
      }
    }
    else if (!strcmp(kind, "core") && us.n < UPD_MAX) {
      upd_entry_t *e = &us.e[us.n];
      memset(e, 0, sizeof(*e));
      p = field(p, e->file, sizeof(e->file));
      p = field(p, e->id, sizeof(e->id));
      p = field(p, e->build, sizeof(e->build));
      p = field(p, f, sizeof(f));
      uint32_t mask = strtoul(f, 0, 16);
      p = field(p, f, sizeof(f));
      e->size = strtoul(f, 0, 10);
      p = field(p, e->sha, sizeof(e->sha));
      p = field(p, e->name, sizeof(e->name));
      field(p, e->group, sizeof(e->group));      // format 3; empty in format 2
      if ((mask >> board) & 1 && e->size && strlen(e->sha) == 64) us.n++;
    }
    line = next;
  }
}

static void compare(void) {
  for (int k = 0; k < us.n; k++) {
    upd_entry_t *e = &us.e[k];
    long have = atol(e->have), avail = atol(e->build);   // builds are yymmddhh
    e->state = !e->have[0] ? UE_NEW : avail > have ? UE_UPDATE : avail == have ? UE_SAME : UE_OLDER;
  }
  qsort(us.e, us.n, sizeof(us.e[0]), by_name);
  us.row = 0;
}

// [update_ignore] of karabas.ini: GET of the file names, as many as a request takes
static void ignore_load(void) {
  for (int k = 0; k < us.n; k++) { us.e[k].ignored = 0; us.e[k].sel = 1; }
  for (int from = 0; from < us.n; ) {
    char req[RPC_MAX], *p = req;
    uint8_t buf[RPC_MAX];
    uint16_t n;
    int to = from;
    *p++ = '0'; *p++ = 0;
    for (; to < us.n && to - from < 40; to++) {
      int len = sizeof(IGNORE) + strlen(us.e[to].file) + 1;
      if ((p - req) + len > RPC_MAX) break;
      memcpy(p, IGNORE, sizeof(IGNORE)); p += sizeof(IGNORE);
      strcpy(p, us.e[to].file); p += strlen(us.e[to].file) + 1;
    }
    if (rpc_call(RPC_CFG, 0, req, (uint16_t) (p - req), buf, sizeof(buf), &n, 3000) != RPC_OK) return;
    const uint8_t *q = buf, *end = buf + n;
    for (int k = from; k < to && q < end; k++) {
      int found = *q++;
      char v[8];
      copy_str(v, sizeof(v), &q, end);
      us.e[k].ignored = found && (v[0] == '1' || !strcasecmp(v, "yes") || !strcasecmp(v, "true"));
      us.e[k].sel = !us.e[k].ignored;
    }
    from = to;
  }
}

// the ticks changed since: SET of [update_ignore] <file> = 1 / 0
static void ignore_save(void) {
  int k = 0, any = 0;
  while (k < us.n) {
    char req[RPC_MAX], *p = req;
    uint8_t buf[8];
    uint16_t n;
    int items = 0;
    *p++ = '0'; *p++ = 0;
    for (; k < us.n && items < 40; k++) {
      upd_entry_t *e = &us.e[k];
      if ((!e->sel) == e->ignored) continue;
      int len = sizeof(IGNORE) + strlen(e->file) + 1 + 2;
      if ((p - req) + len > RPC_MAX) break;
      memcpy(p, IGNORE, sizeof(IGNORE)); p += sizeof(IGNORE);
      strcpy(p, e->file); p += strlen(e->file) + 1;
      *p++ = e->sel ? '0' : '1'; *p++ = 0;
      items++;
    }
    if (!items) break;
    if (rpc_call(RPC_CFG, 1, req, (uint16_t) (p - req), buf, sizeof(buf), &n, 3000) != RPC_OK) return;
    for (int j = 0; j < k; j++) us.e[j].ignored = !us.e[j].sel;
    any = 1;
  }
  if (any) { uint8_t buf[8]; uint16_t n; rpc_call(RPC_CFG, 2, "0", 2, buf, sizeof(buf), &n, 3000); }
}

void us_select(int which) { for (int k = 0; k < us.n; k++) us.e[k].sel = which != 0; }

void us_toggle(int i) { if (i >= 0 && i < us.n) us.e[i].sel ^= 1; }

int us_wanted(const upd_entry_t *e) { return e->sel && (e->state == UE_NEW || e->state == UE_UPDATE); }

int us_selected(uint32_t *bytes) {
  int n = 0;
  uint32_t b = 0;
  for (int k = 0; k < us.n; k++) if (us_wanted(&us.e[k])) { n++; b += us.e[k].size; }
  if (bytes) *bytes = b;
  return n;
}

static void index_get(void) {
  host = &hosts[order[host_try]];
  us.mirror = host->mirror;
  index_n = 0; index_cut = 0;
  http_get(host->host, host->port, UPD_PATH "index.txt", 0, index_sink);
}

// the next host for the index after this one failed; 0: none left
static int index_next(void) {
  if (host_try + 1 >= hosts_n) return 0;
  dbg_puts("update: ");
  dbg_puts(host->host);
  dbg_puts(" failed, the next host\n");
  host_try++;
  index_get();
  return 1;
}

void us_check(void) {
  uint8_t buf[16];
  uint16_t n;
  us.screen = US_CHECK;
  us.error = 0;
  us.fw_service = us.fw_slots = 0;
  strcpy(us.fw_have, "?");
  if (rpc_call(RPC_SYS, 0, 0, 0, buf, sizeof(buf), &n, 1000) == RPC_OK && n >= 12) {
    memcpy(us.fw_have, buf, 8);
    us.fw_have[8] = 0;
    us.fw_service = (buf[10] | buf[11] << 8) >> RPC_UPDATE & 1;
    // flags bit 0: the slots of a bootloader of its layout; bit 1: it takes the images of layout 2
    // (all in 2 MB, firmware #184). v26120501 has bit 0 alone: layout 1, it refuses the images of
    // the mirror, so the row says to update it once by kgff or BOOTSEL
    us.fw_slots = us.fw_service && n >= 14 && (buf[13] & 3) == 3;
  }
  // the chosen mirror (as edited in Setup: tried before Save)
  int m = set_val[S_MIRROR], k = 0;
  if (m < 0 || m >= UPD_MIRRORS) m = 0;
  us.mirror_set = m;
  for (int i = 0; i < HOSTS; i++) if (hosts[i].mirror == m) order[k++] = (uint8_t) i;
  hosts_n = k;
  host_try = 0;
  phase = P_INDEX;
  esp_own(1);
  index_get();
}

// ---- the install ----

static int rpc_update_ms(uint8_t fn, const void *in, uint16_t len, uint32_t ms) {
  uint8_t out[8];
  uint16_t n;
  return rpc_call(RPC_UPDATE, fn, in, len, out, sizeof(out), &n, ms);
}

static int rpc_update(uint8_t fn, const void *in, uint16_t len) { return rpc_update_ms(fn, in, len, 5000); }

static int flush_block(void) {
  if (!block_n) return 1;
  uint8_t req[4 + BLOCK];
  req[0] = (uint8_t) written; req[1] = (uint8_t) (written >> 8); req[2] = (uint8_t) (written >> 16); req[3] = (uint8_t) (written >> 24);
  memcpy(req + 4, block, block_n);
  uint32_t t = R_MS;
  int st = rpc_update(U_WRITE, req, (uint16_t) (4 + block_n));
  us.write_ms += R_MS - t;
  if (st != RPC_OK) return 0;
  written += block_n;
  block_n = 0;
  return 1;
}

static void file_sink(const uint8_t *d, uint32_t n) {
  if (write_failed) return;
  sha256_update(&sha, d, n);
  received += n;
  us.file_done = received;
  us.total_done += n;
  while (n) {
    uint32_t k = BLOCK - block_n;
    if (k > n) k = n;
    memcpy(block + block_n, d, k);
    block_n += k; d += k; n -= k;
    if (block_n == BLOCK && !flush_block()) { write_failed = 1; return; }
  }
}

static void file_get(void) {
  // ?v=: a new build is a new URL for the cache of the CDN (the file name stays the same)
  char path[80];
  snprintf(path, sizeof(path), UPD_PATH "%s?v=%.8s", us.e[us.cur].file, us.e[us.cur].sha);
  http_get(host->host, host->port, path, received, file_sink);
}

static void entry_error(const char *why) {
  snprintf(us.last_error, sizeof(us.last_error), "%s: %s", us.e[us.cur].name, why);
  us.failed++;
}

// the next chosen entry (boot.kg is last: the list is sorted so), or the end
static void next_file(void) {
  for (us.cur++; us.cur < us.n && !us_wanted(&us.e[us.cur]); us.cur++) {}
  if (us.cur >= us.n) { phase = P_NONE; us.screen = US_DONE; esp_fast(0); return; }
  upd_entry_t *e = &us.e[us.cur];
  uint8_t req[4 + 33];
  req[0] = (uint8_t) e->size; req[1] = (uint8_t) (e->size >> 8); req[2] = (uint8_t) (e->size >> 16); req[3] = (uint8_t) (e->size >> 24);
  int len = (int) strlen(e->file) + 1;
  memcpy(req + 4, e->file, len);
  int st = e->fw ? rpc_update(U_FW_BEGIN, req, 4) : rpc_update(U_BEGIN, req, (uint16_t) (4 + len));
  if (st != RPC_OK) {
    entry_error(st == RPC_IO ? "no room on the card" : st == RPC_BUSY ? "the card is busy" : "cannot write it");
    next_file();
    return;
  }
  sha256_init(&sha);
  received = written = block_n = 0;
  write_failed = 0;
  tries = 0;
  us.file_done = 0;
  file_get();
}

// a core new on the card into the group of the index: [groups] <id> = <group> of karabas.ini, only
// when there is no line of it (one the user moved stays)
static void file_group(const upd_entry_t *e) {
  char req[96], *p = req;
  uint8_t buf[64];
  uint16_t n;
  if (!e->group[0] || !e->id[0]) return;
  *p++ = '0'; *p++ = 0;
  p = stpcpy(p, "groups") + 1; p = stpcpy(p, e->id) + 1;
  if (rpc_call(RPC_CFG, 0, req, (uint16_t) (p - req), buf, sizeof(buf), &n, 2000) != RPC_OK || n < 1 || buf[0]) return;
  p = stpcpy(p, e->group) + 1;
  rpc_call(RPC_CFG, 1, req, (uint16_t) (p - req), buf, sizeof(buf), &n, 2000);
}

int us_take_installed(void) { int r = installed_any; installed_any = 0; return r; }

static void file_end(void) {
  uint8_t d[32];
  char hex[65];
  sha256_final(&sha, d);
  sha256_hex(d, hex);
  upd_entry_t *e = &us.e[us.cur];
  if (received != e->size || strcmp(hex, e->sha) != 0) {
    rpc_update(U_ABORT, 0, 0);
    entry_error("the download is damaged");
  } else if (e->fw) {
    us.fw_writing = 1;           // the screen says so first, FW_APPLY on the next tick (fw_apply)
    return;
  } else if (!flush_block() || rpc_update(U_COMMIT, backup, (uint16_t) (strlen(backup) + 1)) != RPC_OK) {
    rpc_update(U_ABORT, 0, 0);
    entry_error("cannot write it");
  } else {
    us.ok++;
    installed_any = 1;
    if (e->state == UE_NEW) file_group(e);
    strcpy(e->have, e->build);
    e->state = UE_SAME;
    if (!strcasecmp(e->file, "boot.kg")) us.boot_done = 1;
  }
  next_file();
}

// the firmware written into slot B by the firmware itself (~10 s, the RPC waits); the board
// starts again after the response, the bootloader copies it (~10 s more, the screen stays)
static void fw_apply(void) {
  upd_entry_t *e = &us.e[us.cur];
  int st = flush_block() ? rpc_update_ms(U_FW_APPLY, 0, 0, FW_APPLY_MS) : RPC_IO;
  us.fw_writing = 0;
  if (st != RPC_OK) {
    rpc_update(U_ABORT, 0, 0);
    entry_error(st == RPC_ARGS ? "not for this board" : "cannot write it");
  } else {
    us.ok++;
    us.fw_done = 1;
    us.boot_done = 0;            // no Restart of the menu: the whole board starts again
    strcpy(e->have, e->build);
    e->state = UE_SAME;
  }
  next_file();
}

void us_install(void) {
  uint8_t t[8];
  uint16_t n;
  ignore_save();
  if (!us_selected(&us.total_size)) return;
  if (!us.fw_service) { fail("Update the firmware of the board first"); return; }
  if (rpc_call(RPC_SYS, 1, 0, 0, t, sizeof(t), &n, 500) == RPC_OK && n >= 8)
    snprintf(backup, sizeof(backup), "backup_%04u-%02u-%02u_%02u-%02u-%02u", (unsigned) (t[0] | t[1] << 8) % 10000,
             t[2] % 100, t[3] % 100, t[4] % 100, t[5] % 100, t[6] % 100);
  else strcpy(backup, "backup_2000-01-01_00-00-00");
  us.screen = US_INSTALL;
  us.ok = us.failed = us.boot_done = us.fw_done = us.fw_writing = 0;
  us.last_error[0] = 0;
  us.total_done = 0;
  us.speed = 0;
  us.write_ms = 0;
  http_stats_clear();
  us.t0 = t_speed = R_MS;
  speed_from = 0;
  us.cur = -1;
  phase = P_FILE;
  esp_own(1);
  us.fast = esp_fast(1);
  if (!us.fast) dbg_puts("update: the ESP stays at 115200\n");   // ~8x slower, still works
  next_file();
}

void us_cancel(void) {
  if (phase == P_FILE) {
    http_cancel();
    rpc_update(U_ABORT, 0, 0);
    snprintf(us.last_error, sizeof(us.last_error), "Stopped");
    phase = P_NONE;
    us.screen = US_DONE;
    esp_fast(0);
  } else if (phase == P_INDEX) {
    http_cancel();
    phase = P_NONE;
    us.screen = US_IDLE;
  }
}

void us_leave(void) {
  us_cancel();
  if (us.screen == US_LIST) ignore_save();
  if (us.screen != US_LIST) us.screen = US_IDLE;
}

int us_tick(void) {
  if (phase == P_NONE) return 0;
  if (us.fw_writing) { fw_apply(); return 1; }
  int st = http_poll();
  if (phase == P_INDEX) {
    if (st == HTTP_ERROR) {
      if (index_next()) return 1;   // the server behind the CDN
      fail(http_error());
      return 1;
    }
    if (st != HTTP_DONE) return 0;
    // not an index (a page of a captive portal): the next host of the mirror too
    int bad = index_cut || index_n < 40 || strncmp(index_buf, "# karabas.uk core mirror", 24) != 0;
    if (bad && index_next()) return 1;
    phase = P_NONE;
    if (index_cut) { fail("The list is too long: update the menu"); return 1; }
    if (index_n < 40 || strncmp(index_buf, "# karabas.uk core mirror", 24) != 0) { fail("Bad list from the server"); return 1; }
    int board = 0;
    uint8_t buf[16];
    uint16_t n;
    if (rpc_call(RPC_SYS, 0, 0, 0, buf, sizeof(buf), &n, 1000) == RPC_OK && n >= 9) board = buf[8];
    parse_index(board);
    installed();
    compare();
    ignore_load();
    us.screen = US_LIST;
    return 1;
  }
  // P_FILE
  if (write_failed) {
    http_cancel();
    rpc_update(U_ABORT, 0, 0);
    entry_error("cannot write it");
    next_file();
    return 1;
  }
  if (st == HTTP_ERROR) {
    if (http_status() >= 400 || ++tries > TRIES) {
      rpc_update(U_ABORT, 0, 0);
      entry_error(http_error());
      next_file();
    } else file_get();           // on from the byte it stopped at
    return 1;
  }
  if (st == HTTP_DONE) { file_end(); return 1; }
  if (R_MS - t_speed >= 1000) {
    uint32_t dt = R_MS - t_speed;
    us.speed = (us.total_done - speed_from) * 1000u / (dt ? dt : 1);
    speed_from = us.total_done;
    t_speed = R_MS;
    return 1;
  }
  return 0;
}
