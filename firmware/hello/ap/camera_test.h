#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <common/bk_err.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAMERA_TEST_WIDTH  640
#define CAMERA_TEST_HEIGHT 480

bk_err_t camera_test_start(void);
bool camera_test_is_ready(void);
bool camera_test_has_frame(void);
const uint8_t *camera_test_get_pages(void);
uint32_t camera_test_get_frame_count(void);
uint32_t camera_test_get_fps(void);
bool camera_test_capture_frame(uint32_t timeout_ms);
const uint8_t *camera_test_get_capture_yuyv(void);

#ifdef __cplusplus
}
#endif
