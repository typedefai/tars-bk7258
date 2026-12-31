#include "camera_test.h"

#include <string.h>
#include <components/log.h>
#include <components/dvp_camera.h>
#include <components/media_types.h>
#include <driver/gpio.h>
#include <driver/i2c.h>
#include <gpio_driver.h>
#include <os/os.h>
#include "sys_driver.h"

#include "frame_buffer.h"
#include "oled_ssd1306.h"
#include "yuv_layout.h"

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
#define CAM_EN_GPIO      GPIO_23
#define CAM_RST_GPIO     GPIO_22
#define CAM_I2C_ID       0
#define CAM_I2C_SCL_GPIO GPIO_20
#define CAM_I2C_SDA_GPIO GPIO_21

/* Debug mode: keep camera rails/RST/MCLK active forever for pin measurements. */
#define CAM_DEBUG_POWER_HOLD 0

#define CAM_WIDTH       CAMERA_TEST_WIDTH
#define CAM_HEIGHT      CAMERA_TEST_HEIGHT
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
static frame_buffer_t *s_capture_fb;
static volatile bool s_capture_request;
static volatile bool s_capture_done;
static volatile bool s_avg_valid;
static volatile uint32_t s_avg_y;
static volatile uint32_t s_avg_u;
static volatile uint32_t s_avg_v;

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

/* MCLK_24M on P27: AUXS_CIS clock = 480MHz / (19 + 1) = 24MHz */
static void camera_mclk_enable(void)
{
    gpio_dev_unmap(GPIO_27);
    gpio_dev_map(GPIO_27, GPIO_DEV_CLK_AUXS_CIS);
    sys_drv_set_auxs_cis(3, 19);
    sys_drv_set_cis_auxs_clk_en(1);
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

    /* GC2145 power-on order: rails -> MCLK -> release RESET (PWDN is tied low) */
    camera_mclk_enable();
    rtos_delay_milliseconds(10);

    bk_gpio_set_output_high(CAM_RST_GPIO); /* release active-low reset */
    rtos_delay_milliseconds(50);

    return BK_OK;
}

static void camera_i2c_scan(uint32_t baud_rate)
{
    static const uint8_t probe_addrs[] = {
        0x3C, 0x3D, 0x30, 0x31, 0x21, 0x20, 0x48, 0x6C,
        0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
        0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F,
    };
    i2c_config_t i2c_cfg = {
        .baud_rate = baud_rate,
        .addr_mode = I2C_ADDR_MODE_7BIT,
    };
    uint8_t dummy = 0;
    uint32_t found = 0;

    if (bk_i2c_init(CAM_I2C_ID, &i2c_cfg) != BK_OK) {
        BK_LOGE(TAG, "I2C0 init failed for scan\r\n");
        return;
    }

    for (uint32_t i = 0; i < sizeof(probe_addrs); i++) {
        uint8_t addr = probe_addrs[i];
        if (bk_i2c_master_write(CAM_I2C_ID, addr, &dummy, 1, 20) == BK_OK) {
            BK_LOGI(TAG, "I2C0 scan @%uHz: ACK 0x%02X\r\n",
                    (unsigned int)baud_rate, (unsigned int)addr);
            found++;
        }
    }
    BK_LOGI(TAG, "I2C0 candidate scan @%uHz done: %u device(s)\r\n",
            (unsigned int)baud_rate, (unsigned int)found);
    bk_i2c_deinit(CAM_I2C_ID);
}

static void camera_i2c_probe_slow(void)
{
    i2c_config_t i2c_cfg = {
        .baud_rate = 20000,
        .addr_mode = I2C_ADDR_MODE_7BIT,
    };
    uint8_t dummy = 0;

    if (bk_i2c_init(CAM_I2C_ID, &i2c_cfg) != BK_OK) {
        BK_LOGE(TAG, "I2C0 init failed for 20kHz probe\r\n");
        return;
    }
    bk_err_t ret = bk_i2c_master_write(CAM_I2C_ID, 0x3C, &dummy, 1, 50);
    BK_LOGI(TAG, "I2C0 0x3C probe @20kHz: %s\r\n", (ret == BK_OK) ? "ACK" : "no ACK");
    bk_i2c_deinit(CAM_I2C_ID);
}

static void camera_bus_idle_check(void)
{
    gpio_dev_unmap(CAM_I2C_SCL_GPIO);
    gpio_dev_unmap(CAM_I2C_SDA_GPIO);
    gpio_config_t cfg = {
        .io_mode = GPIO_INPUT_ENABLE,
        .pull_mode = GPIO_PULL_UP_EN,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };
    bk_gpio_set_config(CAM_I2C_SCL_GPIO, &cfg);
    bk_gpio_set_config(CAM_I2C_SDA_GPIO, &cfg);
    rtos_delay_milliseconds(1);
    BK_LOGI(TAG, "I2C0 idle levels: SCL(P20)=%u SDA(P21)=%u\r\n",
            (unsigned int)bk_gpio_get_input(CAM_I2C_SCL_GPIO),
            (unsigned int)bk_gpio_get_input(CAM_I2C_SDA_GPIO));
    BK_LOGI(TAG, "ctrl levels: RST(P22)=%u EN(P23)=%u\r\n",
            (unsigned int)bk_gpio_get_input(CAM_RST_GPIO),
            (unsigned int)bk_gpio_get_input(CAM_EN_GPIO));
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
    uint32_t sum_u = 0;
    uint32_t sum_v = 0;
    uint8_t ymin = 255;
    uint8_t ymax = 0;
    yuv_layout_t layout = yuv_layout_active();

    for (uint32_t py = 0; py < PREVIEW_H; py++) {
        uint32_t sy = (py * CAM_HEIGHT) / PREVIEW_H;
        const uint8_t *row = yuyv + (uint32_t)sy * CAM_WIDTH * 2;
        for (uint32_t px = 0; px < PREVIEW_W; px++) {
            uint32_t sx = (px * CAM_WIDTH) / PREVIEW_W;
            uint8_t y, u, v;
            yuv_layout_sample_at(row, sx, layout, &y, &u, &v);
            s_luma[py * PREVIEW_W + px] = y;
            sum += y;
            sum_u += u;
            sum_v += v;
            if (y < ymin) {
                ymin = y;
            }
            if (y > ymax) {
                ymax = y;
            }
        }
    }

    uint32_t avg = sum / (PREVIEW_W * PREVIEW_H);
    uint32_t avg_u = sum_u / (PREVIEW_W * PREVIEW_H);
    uint32_t avg_v = sum_v / (PREVIEW_W * PREVIEW_H);
    if (!s_avg_valid) {
        s_avg_y = avg;
        s_avg_u = avg_u;
        s_avg_v = avg_v;
        s_avg_valid = true;
    } else {
        s_avg_y = (s_avg_y * 3U + avg) / 4U;
        s_avg_u = (s_avg_u * 3U + avg_u) / 4U;
        s_avg_v = (s_avg_v * 3U + avg_v) / 4U;
    }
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
        if (s_capture_request && !s_capture_done && s_capture_fb != NULL &&
            frame->length >= CAM_FRAME_SIZE) {
            memcpy(s_capture_fb->frame, frame->frame, CAM_FRAME_SIZE);
            s_capture_fb->width = CAM_WIDTH;
            s_capture_fb->height = CAM_HEIGHT;
            s_capture_fb->length = CAM_FRAME_SIZE;
            s_capture_done = true;
            s_capture_request = false;
        }
        cam_process_preview(frame->frame);
        s_has_frame = true;
        s_frame_count++;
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

#if CAM_DEBUG_POWER_HOLD
    /* Debug hold: EN/RST/MCLK/PWDN stay active forever so rails and pins can be measured. */
    BK_LOGI(TAG, "DEBUG POWER HOLD: EN(P23)=1 RST(P22)=1 MCLK(P27)=24MHz, power stays ON, no camera probe\r\n");
    while (1) {
        rtos_delay_milliseconds(1000);
    }
    return BK_OK;
#endif

    /* bk_dvp keeps this pointer for the lifetime of the handle, so it must be static. */
    static bk_dvp_config_t cfg;
    cfg.i2c_config.id = CAM_I2C_ID;
    cfg.i2c_config.scl_pin = CAM_I2C_SCL_GPIO;
    cfg.i2c_config.sda_pin = CAM_I2C_SDA_GPIO;
    cfg.i2c_config.baud_rate = 50000;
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

    ret = bk_dvp_open(&s_cam_handle, &cfg, &cbs, NULL);
    if (ret != BK_OK) {
        /* bk_dvp_open error path deinit'd I2C0 and disabled MCLK; restore MCLK
         * before probing the bus, then power the camera off before returning. */
        BK_LOGE(TAG, "camera init failed, running I2C diagnostics\r\n");
        camera_mclk_enable();
        rtos_delay_milliseconds(5);
        camera_i2c_scan(100000);
        camera_i2c_probe_slow();
        camera_bus_idle_check();

        /* Do not leave a miswired/unresponsive camera powered indefinitely. */
        bk_gpio_set_output_low(CAM_RST_GPIO);
        bk_gpio_set_output_low(CAM_EN_GPIO);
        BK_LOGE(TAG, "camera init failed, CAM_EN(P23)=0 powered off\r\n");
        return ret;
    }

    s_capture_fb = frame_buffer_display_malloc(CAM_FRAME_SIZE);
    if (s_capture_fb == NULL) {
        BK_LOGE(TAG, "capture buffer alloc failed\r\n");
    }

    s_ready = true;
    return BK_OK;
}

bool camera_test_capture_frame(uint32_t timeout_ms)
{
    if (!s_ready || s_capture_fb == NULL) {
        return false;
    }

    s_capture_done = false;
    s_capture_request = true;

    uint32_t start = rtos_get_time();
    while (!s_capture_done) {
        if ((rtos_get_time() - start) >= timeout_ms) {
            s_capture_request = false;
            return false;
        }
        rtos_delay_milliseconds(5);
    }
    return true;
}

const uint8_t *camera_test_get_capture_yuyv(void)
{
    if (s_capture_fb == NULL || !s_capture_done) {
        return NULL;
    }
    return s_capture_fb->frame;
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

bk_err_t camera_test_read_reg(uint8_t page, uint8_t reg, uint8_t *val)
{
    dvp_sensor_reg_val_t rv;
    bk_err_t ret;

    if (!s_ready || val == NULL) {
        return BK_FAIL;
    }
    rv.reg = 0xFE;
    rv.val = page;
    ret = bk_dvp_sensor_write_register(s_cam_handle, &rv);
    if (ret != BK_OK) {
        return ret;
    }
    rv.reg = reg;
    rv.val = 0;
    ret = bk_dvp_sensor_read_register(s_cam_handle, &rv);
    if (ret != BK_OK) {
        return ret;
    }
    *val = (uint8_t)rv.val;
    return BK_OK;
}

bk_err_t camera_test_write_reg(uint8_t page, uint8_t reg, uint8_t val)
{
    dvp_sensor_reg_val_t rv;
    bk_err_t ret;

    if (!s_ready) {
        return BK_FAIL;
    }
    rv.reg = 0xFE;
    rv.val = page;
    ret = bk_dvp_sensor_write_register(s_cam_handle, &rv);
    if (ret != BK_OK) {
        return ret;
    }
    rv.reg = reg;
    rv.val = val;
    return bk_dvp_sensor_write_register(s_cam_handle, &rv);
}

bool camera_test_get_avg_yuv(uint32_t *y, uint32_t *u, uint32_t *v)
{
    if (!s_avg_valid) {
        return false;
    }
    if (y != NULL) {
        *y = s_avg_y;
    }
    if (u != NULL) {
        *u = s_avg_u;
    }
    if (v != NULL) {
        *v = s_avg_v;
    }
    return true;
}
