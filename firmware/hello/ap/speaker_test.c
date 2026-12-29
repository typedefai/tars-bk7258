#include "speaker_test.h"

#include <components/log.h>
#include <driver/aud_dac.h>
#include <driver/aud_dac_types.h>
#include <driver/gpio.h>
#include <gpio_driver.h>
#include <os/os.h>

#include "audio_play.h"

#define TAG "SPEAKER_LOOP"

/* NS4150B CTRL / PA_EN: wired to H5.2 (BK7258_L Pin8 / GPIO P24).
 * High enables the amplifier, low shuts it down. */
#define SPEAKER_PA_GPIO       GPIO_24
#define SPEAKER_SAMPLE_RATE   16000
#define SPEAKER_FRAME_SIZE    640   /* 20 ms mono 16-bit @ 16 kHz */
#define SPEAKER_POOL_SIZE     (SPEAKER_FRAME_SIZE * 16)
#define SPEAKER_VOLUME        0x20  /* 0x2D = 0 dB -> -13 dB */

static audio_play_t *s_play;

static void speaker_pa_set(bool on)
{
    if (on) {
        bk_gpio_set_output_high(SPEAKER_PA_GPIO);
    } else {
        bk_gpio_set_output_low(SPEAKER_PA_GPIO);
    }
}

void speaker_loopback_set_pa(bool on)
{
    speaker_pa_set(on);
}

/* Pre-initialize the DAC on APLL so audio_play's internal
 * bk_aud_dac_init() (which defaults to XTAL) returns immediately.
 * DMIC needs APLL; switching audio clock to XTAL would stop DMIC. */
static bk_err_t speaker_dac_preinit_apll(void)
{
    aud_dac_config_t dac_cfg = DEFAULT_AUD_DAC_CONFIG();
    dac_cfg.dac_chl = AUD_DAC_CHL_L;
    dac_cfg.samp_rate = SPEAKER_SAMPLE_RATE;
    dac_cfg.dac_gain = SPEAKER_VOLUME;
    dac_cfg.work_mode = AUD_DAC_WORK_MODE_DIFFEN;
    dac_cfg.clk_src = AUD_CLK_APLL;

    bk_err_t ret = bk_aud_dac_init(&dac_cfg);
    BK_LOGI(TAG, "dac preinit apll ret=%d\r\n", ret);
    return ret;
}

bk_err_t speaker_loopback_start(void)
{
    gpio_dev_unmap(SPEAKER_PA_GPIO);

    gpio_config_t cfg = {
        .io_mode = GPIO_OUTPUT_ENABLE,
        .pull_mode = GPIO_PULL_DISABLE,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };

    bk_err_t ret = bk_gpio_set_config(SPEAKER_PA_GPIO, &cfg);
    if (ret != BK_OK) {
        return ret;
    }
    speaker_pa_set(false);

    ret = speaker_dac_preinit_apll();
    if (ret != BK_OK) {
        return ret;
    }

    audio_play_cfg_t play_cfg = DEFAULT_AUDIO_PLAY_CONFIG();
    play_cfg.nChans = 1;
    play_cfg.sampRate = SPEAKER_SAMPLE_RATE;
    play_cfg.bitsPerSample = 16;
    play_cfg.volume = SPEAKER_VOLUME;
    play_cfg.frame_size = SPEAKER_FRAME_SIZE;
    play_cfg.pool_size = SPEAKER_POOL_SIZE;

    s_play = audio_play_create(AUDIO_PLAY_ONBOARD_SPEAKER, &play_cfg);
    if (s_play == NULL) {
        BK_LOGE(TAG, "audio_play_create failed\r\n");
        return BK_FAIL;
    }

    ret = audio_play_open(s_play);
    BK_LOGI(TAG, "audio_play_open ret=%d\r\n", ret);
    if (ret != BK_OK) {
        audio_play_destroy(s_play);
        s_play = NULL;
        return ret;
    }

    BK_LOGI(TAG, "loopback started 16k mono vol=0x%02x\r\n", SPEAKER_VOLUME);
    return BK_OK;
}

int speaker_loopback_write_mono16(const int16_t *samples, uint32_t count)
{
    if (s_play == NULL || samples == NULL || count == 0) {
        return 0;
    }
    return audio_play_write_data(s_play, (char *)samples, count * sizeof(int16_t));
}
