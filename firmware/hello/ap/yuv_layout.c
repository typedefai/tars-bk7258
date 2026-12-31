#include "yuv_layout.h"

#include <string.h>

typedef struct {
    uint8_t y0;
    uint8_t y1;
    uint8_t u;
    uint8_t v;
} yuv_offsets_t;

static const yuv_offsets_t s_offsets[] = {
    [YUV_LAYOUT_AUTO] = {0, 2, 1, 3},
    [YUV_LAYOUT_YUYV] = {0, 2, 1, 3},
    [YUV_LAYOUT_YVYU] = {0, 2, 3, 1},
    [YUV_LAYOUT_UYVY] = {1, 3, 0, 2},
    [YUV_LAYOUT_VYUY] = {1, 3, 2, 0},
    [YUV_LAYOUT_YYUV] = {0, 1, 2, 3},
    [YUV_LAYOUT_UVYY] = {2, 3, 0, 1},
};

/* Verified against the SDK's encoder_example YUYV big-endian test frame:
 * BK7258 DVP/YUV_BUF stores GC2145 YUYV as VYUY bytes [V, Y0, U, Y1]
 * (Cr, Y0, Cb, Y1). Keep this fixed default; auto byte-position detection is
 * unreliable on scenes whose chroma varies more than luma. */
static yuv_layout_t s_auto = YUV_LAYOUT_VYUY;
static yuv_layout_t s_override = YUV_LAYOUT_AUTO;

const char *yuv_layout_name(yuv_layout_t layout)
{
    switch (layout) {
        case YUV_LAYOUT_YUYV:
            return "yuyv";
        case YUV_LAYOUT_YVYU:
            return "yvyu";
        case YUV_LAYOUT_UYVY:
            return "uyvy";
        case YUV_LAYOUT_VYUY:
            return "vyuy";
        case YUV_LAYOUT_YYUV:
            return "yyuv";
        case YUV_LAYOUT_UVYY:
            return "uvyy";
        case YUV_LAYOUT_AUTO:
        default:
            return "auto";
    }
}

bool yuv_layout_parse(const char *name, yuv_layout_t *out)
{
    if (name == NULL || out == NULL) {
        return false;
    }
    if (strcmp(name, "auto") == 0) {
        *out = YUV_LAYOUT_AUTO;
    } else if (strcmp(name, "yuyv") == 0) {
        *out = YUV_LAYOUT_YUYV;
    } else if (strcmp(name, "yvyu") == 0) {
        *out = YUV_LAYOUT_YVYU;
    } else if (strcmp(name, "uyvy") == 0) {
        *out = YUV_LAYOUT_UYVY;
    } else if (strcmp(name, "vyuy") == 0) {
        *out = YUV_LAYOUT_VYUY;
    } else if (strcmp(name, "yyuv") == 0) {
        *out = YUV_LAYOUT_YYUV;
    } else if (strcmp(name, "uvyy") == 0) {
        *out = YUV_LAYOUT_UVYY;
    } else {
        return false;
    }
    return true;
}

yuv_layout_t yuv_layout_auto_detected(void)
{
    return s_auto;
}

yuv_layout_t yuv_layout_override(void)
{
    return s_override;
}

void yuv_layout_set_override(yuv_layout_t layout)
{
    s_override = layout;
}

yuv_layout_t yuv_layout_active(void)
{
    return (s_override != YUV_LAYOUT_AUTO) ? s_override : s_auto;
}

yuv_layout_t yuv_layout_resolve(const char *name)
{
    yuv_layout_t layout = YUV_LAYOUT_AUTO;

    if (name != NULL && yuv_layout_parse(name, &layout) && layout != YUV_LAYOUT_AUTO) {
        return layout;
    }
    return yuv_layout_active();
}

void yuv_layout_analyze(const uint8_t *frame, uint32_t width, uint32_t height,
                        yuv_stats_t *stats, bool update_auto)
{
    uint64_t sum[4] = {0, 0, 0, 0};
    uint64_t diffs[4] = {0, 0, 0, 0};
    uint32_t mn[4] = {255, 255, 255, 255};
    uint32_t mx[4] = {0, 0, 0, 0};
    uint32_t samples = 0;
    uint32_t diff_samples = 0;
    uint32_t groups;
    uint32_t row_step;
    yuv_layout_t detected;

    if (frame == NULL || stats == NULL || width < 2) {
        return;
    }
    groups = width / 2U;
    row_step = height / 32U;
    if (row_step == 0) {
        row_step = 1;
    }
    for (uint32_t y = row_step / 2U; y < height; y += row_step) {
        const uint8_t *row = frame + (size_t)y * width * 2U;
        const uint8_t *prev = NULL;
        for (uint32_t g = 0; g < groups; g++) {
            const uint8_t *p = row + (size_t)g * 4U;
            for (int s = 0; s < 4; s++) {
                uint32_t v = p[s];
                sum[s] += v;
                if (v < mn[s]) {
                    mn[s] = v;
                }
                if (v > mx[s]) {
                    mx[s] = v;
                }
                if (prev != NULL) {
                    uint32_t pv = prev[s];
                    diffs[s] += (v >= pv) ? (v - pv) : (pv - v);
                }
            }
            if (prev != NULL) {
                diff_samples++;
            }
            prev = p;
            samples++;
        }
    }
    if (samples == 0) {
        return;
    }
    for (int s = 0; s < 4; s++) {
        stats->mean[s] = (uint32_t)(sum[s] / samples);
        stats->min[s] = mn[s];
        stats->max[s] = mx[s];
        stats->diff[s] = (diff_samples > 0) ? (uint32_t)(diffs[s] / diff_samples) : 0;
    }

    uint32_t score_yuyv = stats->diff[0] + stats->diff[2]; /* luma at 0,2 */
    uint32_t score_uyvy = stats->diff[1] + stats->diff[3]; /* luma at 1,3 */
    uint32_t score_yyuv = stats->diff[0] + stats->diff[1]; /* luma at 0,1 */
    uint32_t score_uvyy = stats->diff[2] + stats->diff[3]; /* luma at 2,3 */

    uint32_t scores[4] = {score_yuyv, score_uyvy, score_yyuv, score_uvyy};
    /* Luma at 1,3 corresponds to the BK big-endian YUYV storage order (VYUY). */
    yuv_layout_t layouts[4] = {YUV_LAYOUT_YUYV, YUV_LAYOUT_VYUY,
                               YUV_LAYOUT_YYUV, YUV_LAYOUT_UVYY};
    int best_i = 0;
    for (int i = 1; i < 4; i++) {
        if (scores[i] > scores[best_i]) {
            best_i = i;
        }
    }
    detected = layouts[best_i];
    stats->detected = detected;
    (void)update_auto;
}

uint8_t yuv_layout_luma_at(const uint8_t *row, uint32_t x, yuv_layout_t layout)
{
    const yuv_offsets_t *o;
    uint32_t base;

    if (layout < YUV_LAYOUT_YUYV || layout > YUV_LAYOUT_UVYY) {
        layout = YUV_LAYOUT_AUTO;
    }
    o = &s_offsets[layout];
    base = (x & ~1U) * 2U;
    return row[base + ((x & 1U) ? o->y1 : o->y0)];
}

void yuv_layout_sample_at(const uint8_t *row, uint32_t x, yuv_layout_t layout,
                          uint8_t *y, uint8_t *u, uint8_t *v)
{
    const yuv_offsets_t *o;
    uint32_t base;

    if (layout < YUV_LAYOUT_YUYV || layout > YUV_LAYOUT_UVYY) {
        layout = YUV_LAYOUT_AUTO;
    }
    o = &s_offsets[layout];
    base = (x & ~1U) * 2U;
    if (y != NULL) {
        *y = row[base + ((x & 1U) ? o->y1 : o->y0)];
    }
    if (u != NULL) {
        *u = row[base + o->u];
    }
    if (v != NULL) {
        *v = row[base + o->v];
    }
}

static uint8_t clamp_u8(int v)
{
    if (v < 0) {
        return 0;
    }
    if (v > 255) {
        return 255;
    }
    return (uint8_t)v;
}

void yuv_pair_to_bgr_layout(uint8_t *dst0, uint8_t *dst1, const uint8_t *group,
                            yuv_layout_t layout)
{
    const yuv_offsets_t *o;
    int y0;
    int y1;
    int u;
    int v;
    int r;
    int g;
    int b;

    if (layout < YUV_LAYOUT_YUYV || layout > YUV_LAYOUT_UVYY) {
        layout = YUV_LAYOUT_AUTO;
    }
    o = &s_offsets[layout];
    y0 = group[o->y0];
    y1 = group[o->y1];
    u = (int)group[o->u] - 128;
    v = (int)group[o->v] - 128;

    r = y0 + ((1436 * v) >> 10);
    g = y0 - ((352 * u + 731 * v) >> 10);
    b = y0 + ((1814 * u) >> 10);
    dst0[0] = clamp_u8(b);
    dst0[1] = clamp_u8(g);
    dst0[2] = clamp_u8(r);

    r = y1 + ((1436 * v) >> 10);
    g = y1 - ((352 * u + 731 * v) >> 10);
    b = y1 + ((1814 * u) >> 10);
    dst1[0] = clamp_u8(b);
    dst1[1] = clamp_u8(g);
    dst1[2] = clamp_u8(r);
}
