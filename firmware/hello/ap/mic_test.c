#include "mic_test.h"

#include <math.h>
#include <string.h>
#include <components/log.h>
#include <driver/aud_dmic.h>
#include <driver/aud_dmic_types.h>
#include <driver/audio_ring_buff.h>
#include <driver/dma.h>
#include <bk_general_dma.h>
#include <os/os.h>
#include <os/mem.h>

#include "speaker_test.h"

#define TAG "MIC_TEST"

#define MIC_SAMPLE_RATE        32000
#define MIC_FRAME_MS           20
#define MIC_FRAME_BYTES        (MIC_SAMPLE_RATE * 2 * 2 * MIC_FRAME_MS / 1000) /* L+R 16-bit */
#define MIC_FRAME_WORDS        (MIC_FRAME_BYTES / 4)
#define MIC_DMA_SAFE_INTERVAL  8
#define MIC_RING_BYTES         (MIC_FRAME_BYTES * 2 + MIC_DMA_SAFE_INTERVAL)
#define MIC_DMA_BUF_WORDS      (MIC_RING_BYTES / 4)
#define MIC_PLAYBACK_GAIN      2   /* +6 dB software gain for mic playback */
#define MIC_LOOPBACK_SAMPLES   (MIC_FRAME_WORDS / 2) /* 32 kHz stereo -> 16 kHz mono */
#define MIC_RECORD_SECONDS     5
#define MIC_RECORD_FRAMES      (MIC_RECORD_SECONDS * 1000 / MIC_FRAME_MS)
#define MIC_RECORD_SAMPLES     (MIC_RECORD_FRAMES * MIC_LOOPBACK_SAMPLES)
#define MIC_PA_PREP_FRAMES     10  /* enable PA 200 ms before playback */
#define MIC_PLAYBACK_TAIL_FRAMES 15 /* keep PA on 300 ms to drain audio_play queue */

static uint32_t s_dma_buf[MIC_DMA_BUF_WORDS] __attribute__((aligned(4)));
static int16_t s_mono_frame[MIC_LOOPBACK_SAMPLES];
static int16_t *s_record_buf;
static volatile uint32_t s_rec_index;
static volatile uint32_t s_play_index;
static volatile uint32_t s_tail_frames;
static volatile bool s_playing;
static RingBufferContext s_dmic_rb;
static dma_id_t s_dma_id = DMA_ID_MAX;
static beken_semaphore_t s_dma_sem;
static beken_thread_t s_mic_task;
static volatile bool s_ready;
static volatile int s_db_left = -60;
static volatile int s_db_right = -60;
static volatile uint32_t s_isr_count;
static volatile uint32_t s_frame_count;
static volatile uint32_t s_timeout_count;
static volatile uint32_t s_short_count;

static void mic_dma_finish_isr(void)
{
    s_isr_count++;
    if (s_dma_sem) {
        rtos_set_semaphore(&s_dma_sem);
    }
}

/* AUD_CONFIG (0x478000C0) bit3: adc_enable.
 * BK7258 DMIC shares the CIC/decimation chain with the analog ADC.
 * bk_aud_dmic_start() only sets dmic_enable (bit9); without adc_enable
 * the DMIC FIFO never fills (FIFO_STATUS bit23 stays set). */
static void mic_dmic_chain_enable(void)
{
    volatile uint32_t *aud_cfg = (volatile uint32_t *)(0x47800000u + 0xC0u);
    *aud_cfg |= (1u << 3);
}

static void mic_log_status(const char *reason, uint32_t fill)
{
    uint32_t fifo_status = 0;
    uint32_t dma_en = (s_dma_id < DMA_ID_MAX) ? bk_dma_get_enable_status(s_dma_id) : 0;
    uint32_t dma_wp = (s_dma_id < DMA_ID_MAX) ? dma_get_dest_write_addr(s_dma_id) : 0;
    uint32_t dma_remain = (s_dma_id < DMA_ID_MAX) ? bk_dma_get_remain_len(s_dma_id) : 0;

    bk_aud_dmic_get_status(&fifo_status);

    BK_LOGI(TAG,
            "[%s] isr=%u frame=%u timeout=%u short=%u fill=%u dma_en=%u wp=0x%08x remain=%u fifo=0x%08x db=%d/%d\r\n",
            reason, (unsigned int)s_isr_count, (unsigned int)s_frame_count,
            (unsigned int)s_timeout_count, (unsigned int)s_short_count,
            (unsigned int)fill, (unsigned int)dma_en, (unsigned int)dma_wp,
            (unsigned int)dma_remain, (unsigned int)fifo_status,
            s_db_left, s_db_right);
}

static void mic_test_task(void *arg)
{
    (void)arg;
    int16_t frame[MIC_FRAME_BYTES / 2];
    uint32_t frame_count = 0;
    uint32_t last_log_frames = 0;
    uint32_t last_log_timeouts = 0;
    uint32_t last_log_short = 0;

    while (1) {
        if (rtos_get_semaphore(&s_dma_sem, 30) != BK_OK) {
            s_timeout_count++;
        }

        uint32_t fill = ring_buffer_get_fill_size(&s_dmic_rb);
        if (fill < MIC_FRAME_BYTES) {
            s_short_count++;
            if (((s_timeout_count - last_log_timeouts) >= 20) ||
                ((s_short_count - last_log_short) >= 50)) {
                last_log_timeouts = s_timeout_count;
                last_log_short = s_short_count;
                mic_log_status("wait", fill);
            }
            continue;
        }

        uint32_t read_size = ring_buffer_read(&s_dmic_rb, (uint8_t *)frame, MIC_FRAME_BYTES);
        if (read_size != MIC_FRAME_BYTES) {
            continue;
        }

        int64_t sum_l = 0;
        int64_t sum_r = 0;
        int32_t min_l = 0;
        int32_t max_l = 0;
        int32_t min_r = 0;
        int32_t max_r = 0;

        for (uint32_t i = 0; i < MIC_FRAME_WORDS; i++) {
            int32_t l = frame[2 * i];     /* low 16 bits: left mic / U9 (L/R=GND) */
            int32_t r = frame[2 * i + 1]; /* high 16 bits: right mic / U8 (L/R=3V3) */
            sum_l += (int64_t)l * l;
            sum_r += (int64_t)r * r;
            if (l < min_l) min_l = l;
            if (l > max_l) max_l = l;
            if (r < min_r) min_r = r;
            if (r > max_r) max_r = r;
        }

        float rms_l = sqrtf((float)sum_l / (float)MIC_FRAME_WORDS);
        float rms_r = sqrtf((float)sum_r / (float)MIC_FRAME_WORDS);
        float db_l_f = 20.0f * log10f((rms_l + 1.0f) / 32768.0f);
        float db_r_f = 20.0f * log10f((rms_r + 1.0f) / 32768.0f);

        if (db_l_f < -60.0f) {
            db_l_f = -60.0f;
        } else if (db_l_f > 0.0f) {
            db_l_f = 0.0f;
        }
        if (db_r_f < -60.0f) {
            db_r_f = -60.0f;
        } else if (db_r_f > 0.0f) {
            db_r_f = 0.0f;
        }

        if (frame_count == 0) {
            s_db_left = (int)db_l_f;
            s_db_right = (int)db_r_f;
        } else {
            s_db_left = (int)(0.7f * (float)s_db_left + 0.3f * db_l_f);
            s_db_right = (int)(0.7f * (float)s_db_right + 0.3f * db_r_f);
        }
        frame_count++;
        s_frame_count = frame_count;

        /* 32 kHz stereo -> 16 kHz mono (average L+R and 2:1 decimate) */
        for (uint32_t i = 0; i < MIC_LOOPBACK_SAMPLES; i++) {
            int32_t l0 = frame[4 * i];
            int32_t r0 = frame[4 * i + 1];
            int32_t l1 = frame[4 * i + 2];
            int32_t r1 = frame[4 * i + 3];
            int32_t m = (l0 + r0 + l1 + r1) / 4;
            if (m > 32767) {
                m = 32767;
            } else if (m < -32768) {
                m = -32768;
            }
            s_mono_frame[i] = (int16_t)m;
        }

        if (!s_playing) {
            memcpy(&s_record_buf[s_rec_index * MIC_LOOPBACK_SAMPLES],
                   s_mono_frame, sizeof(s_mono_frame));
            s_rec_index++;

            if (s_rec_index == (MIC_RECORD_FRAMES - MIC_PA_PREP_FRAMES)) {
                speaker_loopback_set_pa(true);
            }
            if (s_rec_index >= MIC_RECORD_FRAMES) {
                s_play_index = 0;
                s_tail_frames = 0;
                s_playing = true;
                BK_LOGI(TAG, "record done (%u ms), playback start\r\n",
                        (unsigned int)MIC_RECORD_SECONDS * 1000U);
            }
        } else if (s_play_index < MIC_RECORD_FRAMES) {
            const int16_t *src = &s_record_buf[s_play_index * MIC_LOOPBACK_SAMPLES];
            for (uint32_t i = 0; i < MIC_LOOPBACK_SAMPLES; i++) {
                int32_t m = (int32_t)src[i] * MIC_PLAYBACK_GAIN;
                if (m > 32767) {
                    m = 32767;
                } else if (m < -32768) {
                    m = -32768;
                }
                s_mono_frame[i] = (int16_t)m;
            }
            speaker_loopback_write_mono16(s_mono_frame, MIC_LOOPBACK_SAMPLES);
            s_play_index++;
        } else {
            s_tail_frames++;
            if (s_tail_frames >= MIC_PLAYBACK_TAIL_FRAMES) {
                speaker_loopback_set_pa(false);
                s_rec_index = 0;
                s_playing = false;
                BK_LOGI(TAG, "playback done, recording start\r\n");
            }
        }

        if ((frame_count == 1) || ((frame_count - last_log_frames) >= 50)) {
            last_log_frames = frame_count;
            BK_LOGI(TAG,
                    "frame=%u raw0=%d/%d first=%08x minmax L[%d,%d] R[%d,%d] rms=%u/%u db=%d/%d fill=%u\r\n",
                    (unsigned int)frame_count, frame[0], frame[1],
                    (unsigned int)(s_dma_buf[0]),
                    min_l, max_l, min_r, max_r,
                    (unsigned int)rms_l, (unsigned int)rms_r,
                    s_db_left, s_db_right, (unsigned int)fill);
            mic_log_status("stat", fill);
        }
    }
}

bk_err_t mic_test_start(void)
{
    bk_err_t ret;

    s_record_buf = (int16_t *)psram_malloc(MIC_RECORD_SAMPLES * sizeof(int16_t));
    if (s_record_buf == NULL) {
        BK_LOGE(TAG, "record buffer alloc failed (%u bytes)\r\n",
                (unsigned int)(MIC_RECORD_SAMPLES * sizeof(int16_t)));
        return BK_FAIL;
    }
    s_rec_index = 0;
    s_play_index = 0;
    s_tail_frames = 0;
    s_playing = false;
    speaker_loopback_set_pa(false);

    aud_dmic_config_t dmic_cfg = DEFAULT_AUD_DMIC_CONFIG();
    dmic_cfg.dmic_chl = AUD_DMIC_CHL_LR;
    dmic_cfg.samp_rate = MIC_SAMPLE_RATE;
    dmic_cfg.clk_src = AUD_CLK_APLL;

    ret = bk_aud_dmic_init(&dmic_cfg);
    BK_LOGI(TAG, "dmic init ret=%d rate=%d\r\n", ret, MIC_SAMPLE_RATE);
    if (ret != BK_OK) {
        psram_free(s_record_buf);
        s_record_buf = NULL;
        return ret;
    }

    s_dma_id = bk_dma_alloc(DMA_DEV_AUDIO);
    if (s_dma_id < DMA_ID_0 || s_dma_id >= DMA_ID_MAX) {
        BK_LOGE(TAG, "dma alloc failed: %d\r\n", s_dma_id);
        bk_aud_dmic_deinit();
        psram_free(s_record_buf);
        s_record_buf = NULL;
        return BK_FAIL;
    }

    dma_config_t dma_cfg = {0};
    dma_cfg.mode = DMA_WORK_MODE_REPEAT;
    dma_cfg.chan_prio = 1;
    dma_cfg.trans_type = DMA_TRANS_DEFAULT;
    dma_cfg.src.dev = DMA_DEV_AUD_DMIC;
    dma_cfg.dst.dev = DMA_DEV_DTCM;
    dma_cfg.src.width = DMA_DATA_WIDTH_32BITS;
    dma_cfg.dst.width = DMA_DATA_WIDTH_32BITS;

    uint32_t fifo_addr = 0;
    ret = bk_aud_dmic_get_fifo_addr(&fifo_addr);
    if (ret != BK_OK) {
        goto fail_dma;
    }

    dma_cfg.src.addr_inc_en = DMA_ADDR_INC_ENABLE;
    dma_cfg.src.addr_loop_en = DMA_ADDR_LOOP_ENABLE;
    dma_cfg.src.start_addr = fifo_addr;
    dma_cfg.src.end_addr = fifo_addr + 4;

    dma_cfg.dst.addr_inc_en = DMA_ADDR_INC_ENABLE;
    dma_cfg.dst.addr_loop_en = DMA_ADDR_LOOP_ENABLE;
    dma_cfg.dst.start_addr = (uint32_t)(uintptr_t)s_dma_buf;
    dma_cfg.dst.end_addr = (uint32_t)(uintptr_t)s_dma_buf + MIC_RING_BYTES;

    ret = bk_dma_init(s_dma_id, &dma_cfg);
    if (ret != BK_OK) {
        goto fail_dma;
    }

    bk_dma_set_transfer_len(s_dma_id, MIC_FRAME_BYTES);
#if (CONFIG_SPE)
    bk_dma_set_dest_sec_attr(s_dma_id, DMA_ATTR_SEC);
    bk_dma_set_src_sec_attr(s_dma_id, DMA_ATTR_SEC);
#endif

    ret = rtos_init_semaphore(&s_dma_sem, 4);
    if (ret != BK_OK) {
        goto fail_dma_deinit;
    }

    bk_dma_register_isr(s_dma_id, NULL, (void *)mic_dma_finish_isr);
    bk_dma_enable_finish_interrupt(s_dma_id);
    ring_buffer_init(&s_dmic_rb, (uint8_t *)s_dma_buf, MIC_RING_BYTES,
                     s_dma_id, RB_DMA_TYPE_WRITE);

    ret = bk_dma_start(s_dma_id);
    if (ret != BK_OK) {
        goto fail_sem;
    }

    ret = bk_aud_dmic_start();
    if (ret != BK_OK) {
        bk_dma_stop(s_dma_id);
        goto fail_sem;
    }
    mic_dmic_chain_enable();

    ret = rtos_create_thread(&s_mic_task,
                             BEKEN_DEFAULT_WORKER_PRIORITY,
                             "mic_test",
                             (beken_thread_function_t)mic_test_task,
                             6144,
                             NULL);
    if (ret != BK_OK) {
        bk_aud_dmic_stop();
        bk_dma_stop(s_dma_id);
        goto fail_sem;
    }

    BK_LOGI(TAG, "started dma=%d fifo=0x%08x buf=0x%08x ring=%u frame=%u aud_cfg=0x%08x\r\n",
            s_dma_id, (unsigned int)fifo_addr,
            (unsigned int)(uintptr_t)s_dma_buf,
            MIC_RING_BYTES, MIC_FRAME_BYTES,
            (unsigned int)(*(volatile uint32_t *)(0x47800000u + 0xC0u)));
    s_ready = true;
    return BK_OK;

fail_sem:
    rtos_deinit_semaphore(&s_dma_sem);
    s_dma_sem = NULL;
fail_dma_deinit:
    bk_dma_deinit(s_dma_id);
fail_dma:
    BK_LOGE(TAG, "init failed ret=%d dma=%d\r\n", ret, s_dma_id);
    bk_dma_free(DMA_DEV_AUDIO, s_dma_id);
    s_dma_id = DMA_ID_MAX;
    bk_aud_dmic_deinit();
    psram_free(s_record_buf);
    s_record_buf = NULL;
    return ret != BK_OK ? ret : BK_FAIL;
}

bool mic_test_is_ready(void)
{
    return s_ready;
}

int mic_test_get_db_left(void)
{
    return s_db_left;
}

int mic_test_get_db_right(void)
{
    return s_db_right;
}

bool mic_test_is_playing(void)
{
    return s_playing;
}

uint32_t mic_test_get_progress_ms(void)
{
    uint32_t frames;

    if (!s_playing) {
        frames = s_rec_index;
    } else {
        frames = s_play_index;
    }
    if (frames > MIC_RECORD_FRAMES) {
        frames = MIC_RECORD_FRAMES;
    }
    return frames * MIC_FRAME_MS;
}

uint32_t mic_test_get_total_ms(void)
{
    return MIC_RECORD_SECONDS * 1000U;
}
