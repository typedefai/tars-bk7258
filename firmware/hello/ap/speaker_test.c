#include "speaker_test.h"
#include "tars_voice_pcm.h"

#include <components/log.h>
#include <driver/gpio.h>
#include <gpio_driver.h>
#include <os/os.h>

#include "audio_play.h"

#define TAG "SPK_TEST"

/* NS4150B CTRL / PA_EN: wired to H5.2 (BK7258_L Pin8 / GPIO P24).
 * High enables the amplifier, low shuts it down. */
#define SPEAKER_PA_GPIO       GPIO_24
#define SPEAKER_SAMPLE_RATE   16000
#define SPEAKER_FRAME_SIZE    640   /* 20 ms mono 16-bit @ 16 kHz */
#define SPEAKER_POOL_SIZE     (SPEAKER_FRAME_SIZE * 4)
#define SPEAKER_VOLUME        0x28  /* 1 dB/step, 0x2D = 0 dB -> -5 dB */
#define SPEAKER_PA_DELAY_MS   150
#define SPEAKER_TAIL_MS       250
#define SPEAKER_FIRST_DELAY_MS 1500
#define SPEAKER_INTERVAL_MS   3000

static volatile bool s_speaking;
static volatile uint32_t s_progress;
static beken_thread_t s_speaker_task;

static void speaker_pa_set(bool on)
{
    if (on) {
        bk_gpio_set_output_high(SPEAKER_PA_GPIO);
    } else {
        bk_gpio_set_output_low(SPEAKER_PA_GPIO);
    }
}

static void speaker_test_task(void *arg)
{
    (void)arg;
    audio_play_t *play = NULL;

    audio_play_cfg_t cfg = DEFAULT_AUDIO_PLAY_CONFIG();
    cfg.nChans = 1;
    cfg.sampRate = SPEAKER_SAMPLE_RATE;
    cfg.bitsPerSample = 16;
    cfg.volume = SPEAKER_VOLUME;
    cfg.frame_size = SPEAKER_FRAME_SIZE;
    cfg.pool_size = SPEAKER_POOL_SIZE;

    play = audio_play_create(AUDIO_PLAY_ONBOARD_SPEAKER, &cfg);
    if (play == NULL) {
        BK_LOGE(TAG, "audio_play_create failed\r\n");
        rtos_delete_thread(NULL);
        return;
    }

    bk_err_t ret = audio_play_open(play);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "audio_play_open failed: %d\r\n", ret);
        audio_play_destroy(play);
        rtos_delete_thread(NULL);
        return;
    }

    BK_LOGI(TAG, "speaker ready (PA_EN P24/GPIO_24, voice %u bytes)\r\n",
            (unsigned int)tars_voice_pcm_len);

    while (1) {
        rtos_delay_milliseconds(SPEAKER_FIRST_DELAY_MS);

        speaker_pa_set(true);
        rtos_delay_milliseconds(SPEAKER_PA_DELAY_MS);

        s_progress = 0;
        s_speaking = true;
        BK_LOGI(TAG, "Speaking test voice...\r\n");

        uint32_t offset = 0;
        bool ok = true;
        while (offset < tars_voice_pcm_len) {
            uint32_t chunk = tars_voice_pcm_len - offset;
            if (chunk > SPEAKER_FRAME_SIZE) {
                chunk = SPEAKER_FRAME_SIZE;
            }

            int written = audio_play_write_data(play,
                                                (char *)(tars_voice_pcm + offset),
                                                chunk);
            if (written <= 0) {
                BK_LOGE(TAG, "audio_play_write_data failed: %d\r\n", written);
                ok = false;
                break;
            }

            offset += (uint32_t)written;
            s_progress = (offset * 100U) / tars_voice_pcm_len;
        }

        rtos_delay_milliseconds(SPEAKER_TAIL_MS);
        s_speaking = false;
        s_progress = ok ? 100U : 0U;
        speaker_pa_set(false);
        BK_LOGI(TAG, "Speech %s\r\n", ok ? "done" : "failed");

        rtos_delay_milliseconds(SPEAKER_INTERVAL_MS);
    }
}

bk_err_t speaker_test_start(void)
{
    gpio_dev_unmap(SPEAKER_PA_GPIO);

    gpio_config_t cfg = {
        .io_mode = GPIO_OUTPUT_ENABLE,
        .pull_mode = GPIO_PULL_DISABLE,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };

    bk_err_t ret = bk_gpio_set_config(SPEAKER_PA_GPIO, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "PA_EN gpio config failed: %d\r\n", ret);
        return ret;
    }
    speaker_pa_set(false);

    ret = rtos_create_thread(&s_speaker_task,
                             BEKEN_DEFAULT_WORKER_PRIORITY,
                             "speaker_test",
                             (beken_thread_function_t)speaker_test_task,
                             4096,
                             NULL);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "speaker task create failed: %d\r\n", ret);
        return ret;
    }

    return BK_OK;
}

bool speaker_is_speaking(void)
{
    return s_speaking;
}

uint32_t speaker_get_progress(void)
{
    return s_progress;
}
