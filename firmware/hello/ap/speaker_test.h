#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <common/bk_err.h>

#ifdef __cplusplus
extern "C" {
#endif

bk_err_t speaker_test_start(void);
bool speaker_is_speaking(void);
uint32_t speaker_get_progress(void);

#ifdef __cplusplus
}
#endif
