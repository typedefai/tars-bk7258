#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Byte order of one 4-byte YUV422 macroblock (two horizontal pixels).
 * BK7258 DVP/YUV_BUF can store sensor YUYV in different byte orders; keep all
 * supported permutations so the panel can auto-detect and manually override. */
typedef enum {
    YUV_LAYOUT_AUTO = 0,
    YUV_LAYOUT_YUYV,  /* [Y0, U, Y1, V] */
    YUV_LAYOUT_YVYU,  /* [Y0, V, Y1, U] */
    YUV_LAYOUT_UYVY,  /* [U, Y0, V, Y1] */
    YUV_LAYOUT_VYUY,  /* [V, Y0, U, Y1] */
    YUV_LAYOUT_YYUV,  /* [Y0, Y1, U, V] */
    YUV_LAYOUT_UVYY,  /* [U, V, Y0, Y1] */
} yuv_layout_t;

typedef struct {
    uint32_t mean[4];
    uint32_t min[4];
    uint32_t max[4];
    uint32_t diff[4]; /* mean |b[i] - b[i+4]| within rows, for luma detection */
    yuv_layout_t detected;
} yuv_stats_t;

const char *yuv_layout_name(yuv_layout_t layout);
bool yuv_layout_parse(const char *name, yuv_layout_t *out);

/* Auto layout is updated by yuv_layout_analyze(..., update_auto=true). */
yuv_layout_t yuv_layout_auto_detected(void);
yuv_layout_t yuv_layout_override(void);
void yuv_layout_set_override(yuv_layout_t layout);
/* Effective layout: manual override if set, otherwise auto-detected. */
yuv_layout_t yuv_layout_active(void);
/* Resolve a query-string format name (NULL/auto => active layout). */
yuv_layout_t yuv_layout_resolve(const char *name);

/* Analyze sampled bytes from a YUV422 frame and optionally update auto layout. */
void yuv_layout_analyze(const uint8_t *frame, uint32_t width, uint32_t height,
                        yuv_stats_t *stats, bool update_auto);

/* Luma of pixel x (0-based) from a packed YUV422 row. */
uint8_t yuv_layout_luma_at(const uint8_t *row, uint32_t x, yuv_layout_t layout);

/* Luma and shared chroma of pixel x (0-based) from a packed YUV422 row. */
void yuv_layout_sample_at(const uint8_t *row, uint32_t x, yuv_layout_t layout,
                          uint8_t *y, uint8_t *u, uint8_t *v);

/* Convert one 4-byte YUV422 macroblock (2 horizontal pixels) to BGR888. */
void yuv_pair_to_bgr_layout(uint8_t *dst0, uint8_t *dst1, const uint8_t *group,
                            yuv_layout_t layout);

#ifdef __cplusplus
}
#endif
