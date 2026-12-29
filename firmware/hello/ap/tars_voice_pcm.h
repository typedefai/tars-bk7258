#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 16 kHz, mono, signed 16-bit little-endian PCM: "Hello from TARS. Speaker test OK." */
extern const uint8_t tars_voice_pcm[];
extern const uint32_t tars_voice_pcm_len;

#ifdef __cplusplus
}
#endif
