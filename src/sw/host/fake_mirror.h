// A fake ESP8266 TCP part for the host builds: karabas.uk:80 serving the files of fake_mirror_dir.
#pragma once
#include <stdint.h>
extern const char *fake_mirror_dir;
extern uint32_t *fake_mirror_clock;
int fake_mirror_at(const char *cmd);     // 1: a command of the TCP part, answered
int fake_mirror_sending(void);           // the bytes go to fake_mirror_tx (the request after CIPSEND)
void fake_mirror_tx(uint8_t c);
int fake_mirror_rx(void);                // its answers, -1 none
uint8_t *fake_mirror_read(const char *name, uint32_t *n);   // a file of the directory (malloc), 0 none
int fake_mirror_baud(void);      // the baud of the last AT+UART_CUR
