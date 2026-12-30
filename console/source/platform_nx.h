#pragma once
#include <switch.h>

void platform_log_open(void);
void platform_log_close(void);
u16 platform_new_player_code(void);
Result platform_capture_open(void);
void platform_capture_close(void);
