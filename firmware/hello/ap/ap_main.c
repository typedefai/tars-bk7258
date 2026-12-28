#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include <driver/gpio.h>
#include <gpio_driver.h>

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

    uint32_t level = 0;
    while (1) {
        level = !level;
        if (level) {
            bk_gpio_set_output_high(TEST_LED_GPIO);
            BK_LOGI(TAG, "P25 LED ON\r\n");
        } else {
            bk_gpio_set_output_low(TEST_LED_GPIO);
            BK_LOGI(TAG, "P25 LED OFF\r\n");
        }
        rtos_delay_milliseconds(500);
    }

    return 0;
}
