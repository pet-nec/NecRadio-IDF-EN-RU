#pragma once

#include <stdbool.h>
#include <stdint.h>

/* extra buttons + IR remote (flasher options in kit_config.h); no-op when none fitted */
void hwextra_start(void);

bool ir_set_learn(bool on);
bool ir_bind(uint16_t addr, uint8_t cmd, const char *act);
bool ir_delete(int idx);
int ir_status_json(char *buf, int n);
