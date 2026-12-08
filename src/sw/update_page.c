// The Updates page of Setup (docs/PLAN.md Ф7): update.c checks a mirror of karabas.uk and installs;
// this page draws it. Nothing starts by itself: Check asks the server.
#include <string.h>
#include <stdio.h>
#include "setup_ui.h"
#include "update.h"
#include "rpc.h"
#include "http.h"
#include "mmio.h"
#include "settings.h"

enum { HIT_CHECK = 10, HIT_INSTALL, HIT_OK, HIT_RESTART, HIT_STOP, HIT_PAGE_UP, HIT_PAGE_DOWN, HIT_ROW = 100 };

#define STEP 28
#define ROW_H 30
#define BAR_H 20
#define BOX 16
#define SB_W 6                   // the scrollbar of the list: its width, the gap to the rows
#define NEWER_COLOR 0xe0c040     // the card has a newer build than the server

static int px, pw, py, ph, pfocused;
static int rows = 1, top = 0;
static int sel_btn;              // US_DONE: 0 OK, 1 Restart

static const char *fit(const font_t *f, const char *s, int w) {
  static char b[72];
  strncpy(b, s, sizeof(b) - 1);
  b[sizeof(b) - 1] = 0;
  int n = strlen(b);
  if (gfx_text_width(f, b) <= w) return b;
  while (n > 3 && gfx_text_width(f, b) > w) { b[--n] = 0; b[n - 1] = '.'; b[n - 2] = '.'; b[n - 3] = '.'; }
  return b;
}

static void message(int y, const char *msg, uint32_t color) {
  gfx_text_left(&f27, px + 16, y, fit(&f27, msg, pw - 32), gfx_ramp_alpha(color));
}

static void mb(char *b, int n, uint32_t bytes) {
  snprintf(b, n, "%lu.%lu MB", (unsigned long) (bytes / 1048576), (unsigned long) (bytes % 1048576 * 10 / 1048576));
}

static void bar(int x, int y, int w, uint32_t done, uint32_t total) {
  gfx_round_rect(x, y, w, BAR_H, 4, gfx_ramp_alpha(look.copyright));
  gfx_round_rect(x + 2, y + 2, w - 4, BAR_H - 4, 3, gfx_ramp_over(look.bg, look.copyright));
  if (total && done) {
    uint32_t fw = (uint32_t) ((uint64_t) (w - 4) * (done > total ? total : done) / total);
    if (fw >= 6) gfx_round_rect(x + 2, y + 2, (int) fw, BAR_H - 4, 3, gfx_ramp_over(look.active, look.bg));
  }
}

static uint32_t state_color(const upd_entry_t *e) {
  switch (e->state) {
    case UE_NEW: return look.active;
    case UE_UPDATE: return OK_COLOR;
    case UE_OLDER: return NEWER_COLOR;
    default: return look.copyright;
  }
}

static void box(int x, int cy, int on, uint32_t color, int32_t surf) {
  gfx_round_rect(x, cy - BOX / 2, BOX, BOX, 3, gfx_ramp(color, surf));
  gfx_round_rect(x + 2, cy - BOX / 2 + 2, BOX - 4, BOX - 4, 2, surf == GFX_ALPHA ? gfx_ramp_over(look.bg, color) : gfx_ramp((uint32_t) surf, surf));
  if (on) gfx_round_rect(x + 4, cy - BOX / 2 + 4, BOX - 8, BOX - 8, 1, gfx_ramp(color, surf));
}

static void list(void) {
  const us_t *s = us_state();
  char b[64], m[16];
  uint32_t bytes;
  int n = us_selected(&bytes), y0 = py + TAB_H + 8;
  mb(m, sizeof(m), bytes);
  if (!s->fw_service) gfx_text_left(&f27, px + 16, py + TAB_H / 2, fit(&f27, "Update the firmware first", pw - 200), gfx_ramp_alpha(ERROR_COLOR));
  else {
    if (n) snprintf(b, sizeof(b), "%d to install, %s", n, m);
    else snprintf(b, sizeof(b), "All up to date");
    gfx_text_left(&f27, px + 16, py + TAB_H / 2, b, gfx_ramp_alpha(look.copyright));
  }
  page_button(px + pw - 16 - 160, py, 160, "Install", s->row < 0, pfocused, HIT_INSTALL);
  rows = (ph - (y0 - py)) / ROW_H;
  if (rows < 1) rows = 1;
  if (s->n == 0) { message(y0 + ROW_H / 2, "No cores for this board", look.text); return; }
  int r = s->row < 0 ? 0 : s->row;
  if (r < top) top = r;
  if (r >= top + rows) top = r - rows + 1;
  if (top > s->n - rows) top = s->n > rows ? s->n - rows : 0;
  int sb = s->n > rows;          // a scrollbar when the list does not fit
  int rw_x = px + pw - (sb ? 16 + SB_W + 8 : 16);
  if (sb) {
    // the track, the thumb (its length the share shown, at least a row); a click on the track
    // above / below the thumb pages
    int tx = px + pw - 8 - SB_W, th = rows * ROW_H - 2;
    int len = th * rows / s->n, pos;
    if (len < ROW_H) len = ROW_H;
    pos = (th - len) * top / (s->n - rows);
    gfx_round_rect(tx + SB_W / 2 - 1, y0, 2, th, 1, gfx_ramp_alpha(look.copyright));   // a thin line under the thumb
    gfx_round_rect(tx, y0 + pos, SB_W, len, SB_W / 2, gfx_ramp_alpha(look.active));
    if (pfocused) {
      if (pos > 0) hit_add(tx - 4, y0, SB_W + 8, pos, HIT_PAGE + HIT_PAGE_UP);
      if (pos + len < th) hit_add(tx - 4, y0 + pos + len, SB_W + 8, th - pos - len, HIT_PAGE + HIT_PAGE_DOWN);
    }
  }
  for (int i = 0; i < rows && top + i < s->n; i++) {
    const upd_entry_t *e = &s->e[top + i];
    int y = y0 + i * ROW_H, cy = y + (ROW_H - 2) / 2;
    int row_w = sb ? pw - SB_W - 12 : pw;
    int hovered = pfocused && hit_add(px, y, row_w, ROW_H - 2, HIT_PAGE + HIT_ROW + top + i);
    int32_t surf = pfocused ? row_back(px, y, row_w, ROW_H - 2, top + i == s->row, hovered) : GFX_ALPHA;
    uint32_t c = state_color(e);
    box(px + 20, cy, e->sel, look.text, surf);
    const char *right = e->state == UE_NEW ? "new" : e->build;
    int rw = gfx_text_width(&f27, "26120400");
    gfx_text_right(&f27, rw_x, cy, right, gfx_ramp(c, surf));
    gfx_text_left(&f27, px + 48, cy, fit(&f27, e->name, rw_x - px - 48 - rw - 16), gfx_ramp(e->state == UE_SAME ? look.copyright : look.text, surf));
  }
}

static void draw(int x, int y, int w, int h, int focused) {
  const us_t *s = us_state();
  char b[80], m1[16], m2[16];
  int bx = x + 16;
  px = x; py = y; pw = w; ph = h; pfocused = focused;
  switch (s->screen) {
    case US_IDLE:
      if (set_val[S_MIRROR] == UPD_CUSTOM) snprintf(b, sizeof(b), "Cores from a custom mirror");
      else snprintf(b, sizeof(b), "Cores from the %s mirror", upd_mirror_names[set_val[S_MIRROR]]);
      message(y + STEP / 2, b, look.text);
      message(y + STEP * 3 / 2, "Wi-Fi must be connected", look.copyright);
      page_button(bx, y + 3 * STEP, 220, "Check for updates", 1, focused, HIT_CHECK);
      break;
    case US_CHECK:
      snprintf(b, sizeof(b), "Asking %s...", s->label);
      message(y + STEP / 2, b, look.text);
      break;
    case US_ERROR:
      message(y + STEP / 2, s->error ? s->error : "Error", ERROR_COLOR);
      if (s->error && (strstr(s->error, "connect") || strstr(s->error, "ESP") || strstr(s->error, "No data")))
        message(y + STEP * 3 / 2, "Is Wi-Fi connected?", look.copyright);
      page_button(bx, y + 3 * STEP, 220, "Check again", 1, focused, HIT_CHECK);
      break;
    case US_LIST: list(); break;
    case US_INSTALL: {
      const upd_entry_t *e = &s->e[s->cur < 0 ? 0 : s->cur];
      int done = s->ok + s->failed, total = done;
      for (int k = s->cur; k < s->n; k++) if (k >= 0 && us_wanted(&s->e[k])) total++;
      int bw = w - 32;
      snprintf(b, sizeof(b), "%d of %d: %s", done + 1, total, e->name);
      message(y + STEP / 2, b, look.text);
      bar(bx, y + STEP + 4, bw, s->file_done, e->size);
      mb(m1, sizeof(m1), s->total_done); mb(m2, sizeof(m2), s->total_size);
      snprintf(b, sizeof(b), "%s of %s", m1, m2);
      message(y + STEP * 2 + 16, b, look.text);
      bar(bx, y + STEP * 3 + 4, bw, s->total_done, s->total_size);
      if (s->fw_writing) {
        message(y + STEP * 4 + 16, "Writing the firmware into the flash, about 10 s", OK_COLOR);
        message(y + STEP * 5 + 16, "Do not power off the board", ERROR_COLOR);
      } else if (s->speed) {
        uint32_t left = (s->total_size - s->total_done) / s->speed;
        snprintf(b, sizeof(b), "%lu KB/s, %lu:%02lu left", (unsigned long) (s->speed / 1024), (unsigned long) (left / 60), (unsigned long) (left % 60));
        message(y + STEP * 4 + 16, b, look.copyright);
      }
      { // where the time goes (the speed of the downloads, 2026-12-04): the line, RPC WRITE, the waits
        uint32_t el = R_MS - s->t0;
        if (!el) el = 1;
        snprintf(b, sizeof(b), "%s, write %lu%%, wait %lu%%, %lu of %lu empty", s->fast ? "921600" : "115200",
                 (unsigned long) ((uint64_t) s->write_ms * 100 / el), (unsigned long) ((uint64_t) http_stats.wait_ms * 100 / el),
                 (unsigned long) http_stats.empty, (unsigned long) http_stats.asks);
        if (!s->failed && !s->fw_writing) message(y + STEP * 5 + 16, b, look.copyright);
      }
      if (s->failed) message(y + STEP * 5 + 16, s->last_error, ERROR_COLOR);
      if (!s->fw_writing) page_button(bx, y + STEP * 6 + 8, 140, "Stop", 1, focused, HIT_STOP);
      break;
    }
    case US_DONE: {
      int ly = y + STEP / 2;
      snprintf(b, sizeof(b), "Installed: %d", s->ok);
      message(ly, b, s->ok ? OK_COLOR : look.text);
      if (s->failed) {
        snprintf(b, sizeof(b), "Failed: %d", s->failed);
        message(ly += STEP, b, ERROR_COLOR);
      }
      if (s->last_error[0]) message(ly += STEP, s->last_error, s->failed ? ERROR_COLOR : look.text);
      if (s->fw_done) {
        message(ly += STEP, "New firmware: the board starts again in about 20 s", OK_COLOR);
        message(ly += STEP, "Do not power off the board until the menu is back", ERROR_COLOR);
      }
      else if (s->ok) message(ly += STEP, "The old files are in backup_* on the card", look.copyright);
      page_button(bx, y + STEP * 5, 140, "OK", sel_btn == 0 || !s->boot_done, focused, HIT_OK);
      if (s->boot_done) page_button(bx + 156, y + STEP * 5, 220, "Restart the menu", sel_btn == 1, focused, HIT_RESTART);
      break;
    }
  }
}

static void show(void) {}
static void hide(void) { us_leave(); }
// a list of another mirror than the one chosen now (Setup > System > Update mirror): asked again
static void open(void) {
  const us_t *s = us_state();
  int other = s->mirror_set != set_val[S_MIRROR] || (s->mirror_set == UPD_CUSTOM && strcmp(s->url, set_mirror_url));
  if (s->screen == US_IDLE || s->screen == US_ERROR || (s->screen == US_LIST && other)) us_check();
}

static void list_key(uint8_t key, int enter) {
  us_t *s = (us_t *) us_state();
  if (key == K_UP) s->row = s->row > -1 ? s->row - 1 : -1;
  else if (key == K_DOWN) s->row = s->row + 1 < s->n ? s->row + 1 : s->row;
  else if (key == K_PGUP) s->row = s->row > rows ? s->row - rows : 0;
  else if (key == K_PGDN) s->row = s->row + rows < s->n ? s->row + rows : s->n - 1;
  else if (key == K_A) us_select(1);
  else if (key == 0x11) us_select(0);                      // N
  else if (key == 0x0C) us_install();                      // I
  else if (key == K_SPACE || (enter && s->row >= 0)) us_toggle(s->row);
  else if (enter) us_install();
}

static int key(const key_ev_t *e) {
  const us_t *s = us_state();
  int enter = e->key == K_ENTER || e->key == K_KPENTER;
  if (e->key == K_ESC || (e->key == K_LEFT && !e->repeat && s->screen != US_DONE)) {
    if (s->screen == US_INSTALL || s->screen == US_CHECK) { us_cancel(); return 1; }
    if (s->screen == US_DONE) { us_check(); return 1; }
    return 0;
  }
  switch (s->screen) {
    case US_IDLE: case US_ERROR: if (enter) us_check(); break;
    case US_LIST: list_key(e->key, enter); break;
    case US_DONE:
      if (s->boot_done && (e->key == K_LEFT || e->key == K_RIGHT || e->key == K_TAB)) sel_btn ^= 1;
      else if (enter) { if (s->boot_done && sel_btn) rpc_launch("boot.kg"); else us_check(); }
      break;
  }
  return 1;
}

static int tick(void) { return us_tick(); }

static void click(int id) {
  const us_t *s = us_state();
  if (id >= HIT_ROW && id < HIT_ROW + UPD_MAX) {
    ((us_t *) s)->row = id - HIT_ROW;
    us_toggle(id - HIT_ROW);
  } else switch (id) {
    case HIT_CHECK: us_check(); break;
    case HIT_INSTALL: us_install(); break;
    case HIT_STOP: us_cancel(); break;
    case HIT_PAGE_UP: list_key(K_PGUP, 0); break;
    case HIT_PAGE_DOWN: list_key(K_PGDN, 0); break;
    case HIT_OK: us_check(); break;
    case HIT_RESTART: rpc_launch("boot.kg"); break;
  }
}

static const char *hint(void) {
  static char b[96];
  const us_t *s = us_state();
  switch (s->screen) {
    case US_LIST: {
      if (s->row < 0 || s->row >= s->n) {
        if (s->fw_manual) snprintf(b, sizeof(b), "Firmware %s: update it once by kgff or BOOTSEL", s->fw_have);
        else snprintf(b, sizeof(b), "Firmware %s, latest %s, %s", s->fw_have, s->fw_new[0] ? s->fw_new : "?", s->label);
        return b;
      }
      const upd_entry_t *e = &s->e[s->row];
      char m[16];
      mb(m, sizeof(m), e->size);
      if (!e->sel) snprintf(b, sizeof(b), "Not kept up to date (off)");
      else if (e->fw) snprintf(b, sizeof(b), "Board %s, server %s, %s", e->have, e->build, m);
      else if (e->state == UE_NEW) snprintf(b, sizeof(b), "Not on the card, server %s, %s", e->build, m);
      else snprintf(b, sizeof(b), "Card %s, server %s, %s", e->have, e->build, m);
      return b;
    }
    case US_INSTALL: return "Do not power off the board";
    case US_CHECK: return "Please wait";
    case US_DONE: return s->fw_done ? "Do not power off the board" : s->boot_done ? "The new menu starts on Restart" : "";
    default: return "";
  }
}

static const char *keys(void) {
  switch (us_state()->screen) {
    case US_LIST: return "Enter: on / off   I: install   A: all   N: none   Esc: back";
    case US_INSTALL: return us_state()->fw_writing ? "" : "Esc: stop";
    case US_CHECK: return "Esc: stop";
    case US_DONE: return "Enter: OK";
    default: return "Enter: check   Esc: back";
  }
}

const cpage_t page_update = { open, 0, show, hide, draw, key, tick, click, hint, keys };
