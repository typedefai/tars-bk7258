#include "camera_test.h"

#include <string.h>
#include <components/log.h>
#include <components/dvp_camera.h>
#include <components/media_types.h>
#include <driver/gpio.h>
#include <gpio_driver.h>
#include <os/os.h>

#include "frame_buffer.h"
#include "oled_ssd1306.h"

#define TAG "CAM_TEST"

/* Camera hardware (BK7258_L pinout):
 *   CAM_SCL   -> Pin4  / GPIO P20 / I2C0_SCL
 *   CAM_SDA   -> Pin5  / GPIO P21 / I2C0_SDA
 *   CAM_RST   -> Pin6  / GPIO P22 (active low, pulled up to CAM_IOVDD_2V8)
 *   CAM_EN    -> Pin7  / GPIO P23 (3x LDO CE, active high)
 *   DVP_MCLK  -> Pin51 / GPIO P27
 *   DVP_PCLK  -> Pin57 / GPIO P29
 *   DVP_HSYNC -> Pin56 / GPIO P30
 *   DVP_VSYNC -> Pin61 / GPIO P31
 *   DVP_D0..7 -> Pin58/Pin53/Pin62/Pin66/Pin71/Pin63/Pin72/Pin67
 *                -> GPIO P32..P39
 *   CAM_PWDN  -> hardwired low (not a GPIO)
 */
#define CAM_EN_GPIO     GPIO_23
#define CAM_RST_GPIO    GPIO_22

#define CAM_WIDTH       640
#define CAM_HEIGHT      480
#define CAM_FPS         20
#define CAM_FRAME_SIZE  (CAM_WIDTH * CAM_HEIGHT * 2) /* YUYV 4:2:2 */
#define CAM_FB_COUNT    3

#define PREVIEW_W       75
#define PREVIEW_H       56
#define PREVIEW_X0      ((OLED_WIDTH - PREVIEW_W) / 2)
#define OLED_PAGES      8
#define OLED_PAGE_SIZE  (OLED_WIDTH * OLED_PAGES)

static camera_handle_t s_cam_handle;
static frame_buffer_t *s_fb[CAM_FB_COUNT];
static volatile bool s_fb_used[CAM_FB_COUNT];
static uint8_t s_pages[2][OLED_PAGE_SIZE];
static volatile uint8_t s_page_idx;
static uint8_t s_luma[PREVIEW_W * PREVIEW_H];
static volatile bool s_ready;
static volatile bool s_has_frame;
static volatile uint32_t s_frame_count;
static volatile uint32_t s_fps;
static volatile uint32_t s_err_count;
static uint32_t s_log_time;
static uint32_t s_log_frames;
static volatile uint8_t s_last_min;
static volatile uint8_t s_last_max;
static volatile uint8_t s_last_avg;
static volatile uint32_t s_last_seq;

static bk_err_t camera_gpio_output(gpio_id_t gpio)
{
    gpio_dev_unmap(gpio);

    gpio_config_t cfg = {
        .io_mode = GPIO_OUTPUT_ENABLE,
        .pull_mode = GPIO_PULL_DISABLE,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };
    return bk_gpio_set_config(gpio, &cfg);
}

static bk_err_t camera_power_on(void)
{
    bk_err_t ret = camera_gpio_output(CAM_EN_GPIO);
    if (ret != BK_OK) {
        return ret;
    }
    ret = camera_gpio_output(CAM_RST_GPIO);
    if (ret != BK_OK) {
        return ret;
    }

    bk_gpio_set_output_low(CAM_EN_GPIO);
    bk_gpio_set_output_low(CAM_RST_GPIO);
    rtos_delay_milliseconds(5);

    bk_gpio_set_output_high(CAM_EN_GPIO); /* enable 2.8V / 1.8V / 2.8V LDOs */
    rtos_delay_milliseconds(20);

    bk_gpio_set_output_high(CAM_RST_GPIO); /* release active-low reset */
    rtos_delay_milliseconds(30);

    BK_LOGI(TAG, "power on: EN(P23)=1 RST(P22)=1\r\n");
    return BK_OK;
}

static frame_buffer_t *cam_fb_alloc(image_format_t format, uint32_t size)
{
    (void)format;
    (void)size;

    int slot = -1;
    bool need_alloc = false;

    GLOBAL_INT_DECLARATION();
    GLOBAL_INT_DISABLE();
    for (int i = 0; i < CAM_FB_COUNT; i++) {
        if (s_fb[i] != NULL && !s_fb_used[i]) {
            s_fb_used[i] = true;
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < CAM_FB_COUNT; i++) {
            if (s_fb[i] == NULL) {
                s_fb_used[i] = true;
                slot = i;
                need_alloc = true;
                break;
            }
        }
    }
    GLOBAL_INT_RESTORE();

    if (slot < 0) {
        return NULL;
    }

    if (need_alloc) {
        frame_buffer_t *fb = frame_buffer_display_malloc(CAM_FRAME_SIZE);
        if (fb == NULL) {
            GLOBAL_INT_DISABLE();
            s_fb_used[slot] = false;
            GLOBAL_INT_RESTORE();
            return NULL;
        }
        GLOBAL_INT_DISABLE();
        s_fb[slot] = fb;
        GLOBAL_INT_RESTORE();
    }

    return s_fb[slot];
}

static void cam_fb_release(frame_buffer_t *fb)
{
    if (fb == NULL) {
        return;
    }

    GLOBAL_INT_DECLARATION();
    GLOBAL_INT_DISABLE();
    for (int i = 0; i < CAM_FB_COUNT; i++) {
        if (s_fb[i] == fb) {
            s_fb_used[i] = false;
            break;
        }
    }
    GLOBAL_INT_RESTORE();
}

static void cam_process_preview(const uint8_t *yuyv)
{
    uint32_t sum = 0;
    uint8_t ymin = 255;
    uint8_t ymax = 0;

    /* YUYV: byte 0 = Y0, byte 1 = U, byte 2 = Y1, byte 3 = V */
    for (uint32_t py = 0; py < PREVIEW_H; py++) {
        uint32_t sy = (py * CAM_HEIGHT) / PREVIEW_H;
        const uint8_t *row = yuyv + (uint32_t)sy * CAM_WIDTH * 2;
        for (uint32_t px = 0; px < PREVIEW_W; px++) {
            uint32_t sx = (px * CAM_WIDTH) / PREVIEW_W;
            uint8_t y = row[sx * 2];
            s_luma[py * PREVIEW_W + px] = y;
            sum += y;
            if (y < ymin) {
                ymin = y;
            }
            if (y > ymax) {
                ymax = y;
            }
        }
    }

    uint32_t avg = sum / (PREVIEW_W * PREVIEW_H);
    uint32_t thr = avg;
    if (thr < 35) {
        thr = 35;
    } else if (thr > 220) {
        thr = 220;
    }

    uint8_t back = (uint8_t)(s_page_idx ^ 1U);
    memset(s_pages[back], 0, OLED_PAGE_SIZE);

    for (uint32_t py = 0; py < PREVIEW_H; py++) {
        uint8_t page = (uint8_t)(py >> 3);
        uint8_t bit = (uint8_t)(1U << (py & 7U));
        const uint8_t *lrow = &s_luma[py * PREVIEW_W];
        for (uint32_t px = 0; px < PREVIEW_W; px++) {
            if (lrow[px] > thr) {
                s_pages[back][page * OLED_WIDTH + PREVIEW_X0 + px] |= bit;
            }
        }
    }

    s_last_min = ymin;
    s_last_max = ymax;
    s_last_avg = (uint8_t)avg;
    s_page_idx = back;
}

static void cam_frame_complete(image_format_t format, frame_buffer_t *frame, int result)
{
    if (frame == NULL) {
        return;
    }

    if (result == 0 && format == IMAGE_YUV && frame->frame != NULL) {
        cam_process_preview(frame->frame);
        s_has_frame = true;
        s_frame_count++;
        s_last_seq = frame->sequence;
    } else {
        s_err_count++;
    }

    uint32_t now = rtos_get_time();
    if (s_log_time == 0) {
        s_log_time = now;
        s_log_frames = s_frame_count;
    } else if ((now - s_log_time) >= 2000) {
        uint32_t df = s_frame_count - s_log_frames;
        uint32_t dt = now - s_log_time;
        s_fps = (dt > 0) ? (df * 1000U / dt) : 0;
        s_log_frames = s_frame_count;
        s_log_time = now;
        BK_LOGI(TAG, "frames=%u fps=%u seq=%u len=%u fmt=%d Y[min=%u max=%u avg=%u] err=%u\r\n",
                (unsigned int)s_frame_count, (unsigned int)s_fps,
                (unsigned int)s_last_seq, (unsigned int)frame->length,
                (int)frame->fmt, s_last_min, s_last_max, s_last_avg,
                (unsigned int)s_err_count);
    }

    cam_fb_release(frame);
}

bk_err_t camera_test_start(void)
{
    if (s_ready) {
        return BK_OK;
    }

    bk_err_t ret = camera_power_on();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "power on failed: %d\r\n", ret);
        return ret;
    }

    bk_dvp_config_t cfg = {0};
    cfg.i2c_config.id = 0;
    cfg.i2c_config.scl_pin = 20;
    cfg.i2c_config.sda_pin = 21;
    cfg.i2c_config.baud_rate = 100000;
    cfg.i2c_config.flags = 0;

    /* CAM_RST / CAM_EN are controlled manually above */
    cfg.reset_pin = 0xFF;
    cfg.pwdn_pin = 0xFF;

    cfg.io_config.data_width = SENSOR_BITS_WIDTH_8BIT;
    memset(cfg.io_config.data_pin, 0xFF, sizeof(cfg.io_config.data_pin));
    for (uint8_t i = 0; i < 8; i++) {
        cfg.io_config.data_pin[i] = (uint8_t)(32 + i);
    }
    cfg.io_config.vsync_pin = 31;
    cfg.io_config.hsync_pin = 30;
    cfg.io_config.xclk_pin = 27;
    cfg.io_config.pclk_pin = 29;

    cfg.clk_source = MCLK_24M;
    cfg.img_format = IMAGE_YUV;
    cfg.width = CAM_WIDTH;
    cfg.height = CAM_HEIGHT;
    cfg.fps = CAM_FPS;
    cfg.user_data = NULL;

    static const bk_dvp_callback_t cbs = {
        .malloc = cam_fb_alloc,
        .complete = cam_frame_complete,
    };

    BK_LOGI(TAG, "GC2145 open: I2C0 P20/P21 RST P22 EN P23 %ux%u %ufps YUV\r\n",
            CAM_WIDTH, CAM_HEIGHT, CAM_FPS);
    ret = bk_dvp_open(&s_cam_handle, &cfg, &cbs, NULL);
    BK_LOGI(TAG, "bk_dvp_open ret=%d\r\n", ret);
    if (ret != BK_OK) {
        /* Do not leave a miswired/unresponsive camera powered indefinitely. */
        bk_gpio_set_output_low(CAM_RST_GPIO);
        bk_gpio_set_output_low(CAM_EN_GPIO);
        BK_LOGE(TAG, "camera init failed, CAM_EN(P23)=0 powered off\r\n");
        return ret;
    }

    s_ready = true;
    return BK_OK;
}

bool camera_test_is_ready(void)
{
    return s_ready;
}

bool camera_test_has_frame(void)
{
    return s_has_frame;
}

const uint8_t *camera_test_get_pages(void)
{
    return s_pages[s_page_idx];
}

uint32_t camera_test_get_frame_count(void)
{
    return s_frame_count;
}

uint32_t camera_test_get_fps(void)
{
    return s_fps;
}
