#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include <os/str.h>
#include <driver/gpio.h>
#include <gpio_driver.h>

#include "oled_ssd1306.h"
#include "speaker_test.h"

#define TAG "TARS_HELLO"
#define TEST_LED_GPIO GPIO_25

static void led_init(void)
{
    gpio_dev_unmap(TEST_LED_GPIO);

    gpio_config_t cfg = {
        .io_mode = GPIO_OUTPUT_ENABLE,
        .pull_mode = GPIO_PULL_DISABLE,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };

    bk_err_t ret = bk_gpio_set_config(TEST_LED_GPIO, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "gpio set config failed: %d\r\n", ret);
    }
}

static void oled_show_status(uint32_t tick)
{
    char line[24];

    oled_clear();
    oled_draw_string(0, 0, "TARS", 2);

    if (speaker_is_speaking()) {
        os_snprintf(line, sizeof(line), "SPEAKING %u%%",
                    (unsigned int)speaker_get_progress());
        oled_draw_string(0, 18, line, 1);
        oled_draw_string(0, 29, "Hello from TARS", 1);
        oled_draw_string(0, 40, "Speaker test OK", 1);
        oled_draw_string(0, 52, "P25 LED blink", 1);
    } else {
        oled_draw_string(0, 18, "Speaker ready", 1);
        os_snprintf(line, sizeof(line), "I2C1 P0/P1 0x%02X", oled_get_addr());
        oled_draw_string(0, 29, line, 1);
        oled_draw_string(0, 40, "P25 LED blink", 1);
        os_snprintf(line, sizeof(line), "tick %u", (unsigned int)tick);
        oled_draw_string(0, 52, line, 1);
    }

    bk_err_t ret = oled_flush();
    if (ret != BK_OK) {
        BK_LOGW(TAG, "oled flush failed: %d\r\n", ret);
    }
}

int main(void)
{
    bk_err_t ret = bk_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "bk_init failed: %d\r\n", ret);
        return -1;
    }

    ret = bk_gpio_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "gpio driver init failed: %d\r\n", ret);
        return -1;
    }

    led_init();
    bk_gpio_set_output_low(TEST_LED_GPIO);
    BK_LOGI(TAG, "Hello from TARS BK7258! Test LED on Pin9 / GPIO P25\r\n");

    ret = oled_init();
    bool oled_ok = (ret == BK_OK);
    if (!oled_ok) {
        BK_LOGE(TAG, "OLED init failed: %d (I2C1: P0=SCL, P1=SDA)\r\n", ret);
    }

    ret = speaker_test_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "speaker test start failed: %d\r\n", ret);
    }

    uint32_t tick = 0;
    uint32_t led_div = 0;
    bool led_level = false;

    while (1) {
        if (led_div == 0) {
            led_level = !led_level;
            if (led_level) {
                bk_gpio_set_output_high(TEST_LED_GPIO);
                BK_LOGI(TAG, "P25 LED ON\r\n");
            } else {
                bk_gpio_set_output_low(TEST_LED_GPIO);
                BK_LOGI(TAG, "P25 LED OFF\r\n");
            }
        }
        led_div = (led_div + 1) % 2;

        if (oled_ok) {
            oled_show_status(tick / 2);
        }

        tick++;
        rtos_delay_milliseconds(250);
    }

    return 0;
}
