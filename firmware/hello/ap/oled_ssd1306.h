#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <common/bk_err.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OLED_WIDTH  128
#define OLED_HEIGHT 64

bk_err_t oled_init(void);
void oled_clear(void);
void oled_blit_pages(const uint8_t *pages);
void oled_draw_string(uint8_t x, uint8_t y, const char *text, uint8_t scale);
bk_err_t oled_flush(void);

uint8_t oled_get_addr(void);
bool oled_is_ready(void);

#ifdef __cplusplus
}
#endif
