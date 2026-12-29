#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <common/bk_err.h>

#ifdef __cplusplus
extern "C" {
#endif

bk_err_t speaker_loopback_start(void);
int speaker_loopback_write_mono16(const int16_t *samples, uint32_t count);
void speaker_loopback_set_pa(bool on);

#ifdef __cplusplus
}
#endif
