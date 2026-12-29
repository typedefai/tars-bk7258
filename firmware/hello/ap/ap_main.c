#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include <os/str.h>

#include "oled_ssd1306.h"
#include "mic_test.h"
#include "speaker_test.h"

#define TAG "TARS_HELLO"

static void mic_format_line(char *out, size_t len, char channel, int db)
{
    char bar[11];
    int pct = (db + 60) * 100 / 60;

    if (pct < 0) {
        pct = 0;
    } else if (pct > 100) {
        pct = 100;
    }

    int filled = pct * 10 / 100;
    for (int i = 0; i < 10; i++) {
        bar[i] = (i < filled) ? '#' : '-';
    }
    bar[10] = '\0';

    os_snprintf(out, len, "%c:%3ddB %s", channel, db, bar);
}

static void oled_show_status(void)
{
    char line[24];

    oled_clear();
    oled_draw_string(0, 0, "TARS", 2);

    if (mic_test_is_ready()) {
        bool playing = mic_test_is_playing();
        uint32_t elapsed = mic_test_get_progress_ms();
        uint32_t total = mic_test_get_total_ms();

        os_snprintf(line, sizeof(line), "%s %u.%us/%u.%us",
                    playing ? "PLAY" : "REC ",
                    (unsigned int)(elapsed / 1000), (unsigned int)((elapsed % 1000) / 100),
                    (unsigned int)(total / 1000), (unsigned int)((total % 1000) / 100));
        oled_draw_string(0, 18, line, 1);

        mic_format_line(line, sizeof(line), 'L', mic_test_get_db_left());
        oled_draw_string(0, 29, line, 1);

        mic_format_line(line, sizeof(line), 'R', mic_test_get_db_right());
        oled_draw_string(0, 40, line, 1);

        char bar[16];
        int filled = (total > 0) ? (int)((elapsed * 10U) / total) : 0;
        if (filled > 10) {
            filled = 10;
        }
        int pos = 0;
        bar[pos++] = '[';
        for (int i = 0; i < 10; i++) {
            bar[pos++] = (i < filled) ? '#' : '-';
        }
        bar[pos++] = ']';
        bar[pos] = '\0';
        oled_draw_string(0, 52, bar, 1);
    } else {
        oled_draw_string(0, 18, "MIC INIT FAIL", 1);
        oled_draw_string(0, 29, "P8 CLK / P9 DAT", 1);
    }

    oled_flush();
}

int main(void)
{
    if (bk_init() != BK_OK) {
        return -1;
    }

    bk_err_t oled_ret = oled_init();
    bool oled_ok = (oled_ret == BK_OK);
    BK_LOGI(TAG, "oled init ret=%d\r\n", oled_ret);

    bk_err_t spk_ret = speaker_loopback_start();
    BK_LOGI(TAG, "speaker loopback start ret=%d\r\n", spk_ret);

    bk_err_t mic_ret = mic_test_start();
    BK_LOGI(TAG, "mic test start ret=%d\r\n", mic_ret);

    while (1) {
        if (oled_ok) {
            oled_show_status();
        }
        rtos_delay_milliseconds(250);
    }

    return 0;
}
