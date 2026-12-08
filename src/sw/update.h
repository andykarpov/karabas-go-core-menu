// The core updates of Setup > Updates (docs/PLAN.md Ф7): the index of a mirror of karabas.uk
// against the cores on the card, then the chosen .kg downloaded, checked (sha256) and written by
// the firmware (RPC 5 UPDATE: a .tmp, then in place of the old file, that one into a kgff backup).
#pragma once
#include <stdint.h>
#include "ui.h"
#include "http.h"

#define UPD_MAX 128
// the mirrors (Setup > System > Update mirror, karabas.ini [update] mirror = the number; only the
// chosen one is asked): their names for the setting; the hosts are in update.c. Custom: the address
// typed in Setup (set_mirror_url, karabas.ini [update] url). A new mirror goes last, after Custom
// (the numbers of the ini stay)
#define UPD_MIRRORS 4
#define UPD_CUSTOM 3
extern const char *const upd_mirror_names[UPD_MIRRORS];
#define UPD_PATH "/dl/cores/"

// a core of the index: its state against the card
enum { UE_NEW, UE_UPDATE, UE_SAME, UE_OLDER };   // not on the card, newer, the same, the card has a newer one
typedef struct {
  char file[33], id[33], name[33], build[9], have[9], sha[65];
  char group[24];                // the group of the core list (index format 3, karabas-go cores.json)
  uint32_t size;
  uint8_t state;
  uint8_t sel;                   // kept up to date (kgff): installed when new or newer; off = in [update_ignore]
  uint8_t ignored;               // as karabas.ini [update_ignore] has it
  uint8_t fw;                    // the firmware image of the board (.kgfw), last in the list
} upd_entry_t;

enum { US_IDLE, US_CHECK, US_LIST, US_INSTALL, US_DONE, US_ERROR };
typedef struct {
  uint8_t screen;
  const char *error;             // US_ERROR, the reason
  upd_entry_t e[UPD_MAX];
  int n;                         // entries of this board
  int row;                       // the cursor of the list (-1: the Install button)
  char fw_have[9], fw_new[16];   // the firmware build of the board, the latest release (tag)
  int mirror;                    // the mirror asked / that gave the list (an index of upd_mirror_names)
  int mirror_set;                // the one chosen in Setup at the check: another chosen since = check again
  char url[64];                  // ... and the custom address then (another typed since = check again)
  char label[40];                // the mirror named on the page: its name, the host of Custom
  int fw_service;                // the firmware has RPC UPDATE
  int fw_slots;                  // ... and the slots of layout 2: it installs a firmware (SYS INFO flags 0, 1)
  int fw_manual;                 // the index has a firmware of the board, this one has no slots (BOOTSEL once)
  int fw_done;                   // a firmware staged: the board starts again
  int fw_writing;                // the firmware downloaded, written into the flash next (FW_APPLY, ~10 s): drawn first
  // installing
  int cur;                       // the entry being installed
  uint32_t file_done, total_done, total_size, t0, speed;   // speed: bytes / s
  int ok, failed, boot_done;     // results; boot.kg installed (the menu starts again)
  char last_error[64];
  // the speed counters (the screen of the install): the ESP at 921600, ms in RPC WRITE, the
  // receive (http_stats)
  int fast;
  uint32_t write_ms;
} us_t;

const us_t *us_state(void);
void us_check(void);             // the index downloaded and compared
void us_install(void);           // the entries kept and new or newer, boot.kg last
void us_cancel(void);            // a download stopped (its .tmp dropped)
void us_toggle(int i);
void us_select(int which);       // 0 none, 1 all
int us_selected(uint32_t *bytes);   // to install: kept and new or newer
int us_wanted(const upd_entry_t *e);
int us_tick(void);               // 1: draw again
void us_leave(void);             // Setup left: the ESP free, the ticks saved
int us_take_installed(void);     // 1 once after cores were installed: the core list read again
