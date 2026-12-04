// The core updates of Setup > Updates (docs/PLAN.md Ф7): the index of the mirror of karabas.uk
// against the cores on the card, then the chosen .kg downloaded, checked (sha256) and written by
// the firmware (RPC 5 UPDATE: a .tmp, then in place of the old file, that one into a kgff backup).
#pragma once
#include <stdint.h>
#include "ui.h"

#define UPD_MAX 128
#define UPD_HOST "karabas.uk"
#define UPD_PATH "/dl/cores/"

// a core of the index: its state against the card
enum { UE_NEW, UE_UPDATE, UE_SAME, UE_OLDER };   // not on the card, newer, the same, the card has a newer one
typedef struct {
  char file[33], name[33], build[9], have[9], sha[65];
  uint32_t size;
  uint8_t state, sel;
} upd_entry_t;

enum { US_IDLE, US_CHECK, US_LIST, US_INSTALL, US_DONE, US_ERROR };
typedef struct {
  uint8_t screen;
  const char *error;             // US_ERROR, the reason
  upd_entry_t e[UPD_MAX];
  int n;                         // entries of this board
  int row;                       // the cursor of the list (-1: the Install button)
  char fw_have[9], fw_new[16];   // the firmware build of the board, the latest release (tag)
  int fw_service;                // the firmware has RPC UPDATE
  // installing
  int cur;                       // the entry being installed
  uint32_t file_done, total_done, total_size, t0, speed;   // speed: bytes / s
  int ok, failed, boot_done;     // results; boot.kg installed (the menu starts again)
  char last_error[64];
} us_t;

const us_t *us_state(void);
void us_check(void);             // the index downloaded and compared
void us_install(void);           // the chosen entries, boot.kg last
void us_cancel(void);            // a download stopped (its .tmp dropped)
void us_toggle(int i);
void us_select(int which);       // 0 none, 1 the new and newer ones
int us_selected(uint32_t *bytes);
int us_tick(void);               // 1: draw again
void us_leave(void);             // Setup left: the ESP free
