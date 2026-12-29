#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <common/bk_err.h>

#ifdef __cplusplus
extern "C" {
#endif

bk_err_t mic_test_start(void);
bool mic_test_is_ready(void);
int mic_test_get_db_left(void);
int mic_test_get_db_right(void);
bool mic_test_is_playing(void);
uint32_t mic_test_get_progress_ms(void);
uint32_t mic_test_get_total_ms(void);

#ifdef __cplusplus
}
#endif
