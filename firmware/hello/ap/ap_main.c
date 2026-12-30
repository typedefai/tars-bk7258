#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include <os/str.h>

#include "media_service.h"
#include "oled_ssd1306.h"
#include "camera_test.h"

#define TAG "TARS_CAM"

static void oled_show_camera(void)
{
    char line[24];

    if (!camera_test_is_ready()) {
        oled_clear();
        oled_draw_string(0, 0, "CAM FAIL", 2);
        oled_draw_string(0, 22, "GC2145 SCCB I2C0", 1);
        oled_draw_string(0, 34, "SCL=P20 SDA=P21", 1);
        oled_draw_string(0, 46, "RST=P22 EN=P23", 1);
        oled_flush();
        return;
    }

    if (!camera_test_has_frame()) {
        oled_clear();
        oled_draw_string(0, 0, "CAM READY", 2);
        oled_draw_string(0, 22, "waiting frame...", 1);
        oled_draw_string(0, 34, "GC2145 640x480", 1);
        oled_flush();
        return;
    }

    oled_blit_pages(camera_test_get_pages());

    uint32_t fps = camera_test_get_fps();
    if (fps == 0) {
        os_snprintf(line, sizeof(line), "GC2145 640x480 --");
    } else {
        os_snprintf(line, sizeof(line), "GC2145 640x480 %ufps", (unsigned int)fps);
    }
    oled_draw_string(0, 56, line, 1);
    oled_flush();
}

int main(void)
{
    if (bk_init() != BK_OK) {
        return -1;
    }

    int media_ret = media_service_init();
    BK_LOGI(TAG, "media_service_init ret=%d\r\n", media_ret);

    bk_err_t oled_ret = oled_init();
    bool oled_ok = (oled_ret == BK_OK);
    BK_LOGI(TAG, "oled init ret=%d\r\n", oled_ret);

    bk_err_t cam_ret = camera_test_start();
    BK_LOGI(TAG, "camera test start ret=%d\r\n", cam_ret);

    while (1) {
        if (oled_ok) {
            oled_show_camera();
        }
        rtos_delay_milliseconds(250);
    }

    return 0;
}
