#pragma once

#include <common/bk_include.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bk_err_t sdcard_test_start(void);
bool sdcard_test_is_mounted(void);
void sdcard_test_get_usage(uint32_t *total_mb, uint32_t *free_mb, uint32_t *cluster_kb);
bk_err_t sdcard_test_capture_bmp(const char *filename, uint32_t *out_size);
uint32_t sdcard_test_list_text(char *out, uint32_t out_len);

#ifdef __cplusplus
}
#endif
