#include "sdcard_test.h"

#include <stdio.h>
#include <string.h>
#include <components/log.h>
#include <driver/gpio.h>
#include <driver/sd_card.h>
#include <gpio_driver.h>
#include <os/os.h>

#include "camera_test.h"
#include "diskio.h"
#include "ff.h"

#define TAG "SD_TEST"

#define SD_VOLUME_STR      "1:"
#define SD_TEST_PATH       "1:/TARS_SD.TXT"
#define SD_TEST_TEXT       "TARS BK7258 SDIO FATFS test\r\n"
#define SD_DEFAULT_CAPTURE_NAME "TARS_CAP.BMP"
#define SD_BMP_ROW_SIZE    (CAMERA_TEST_WIDTH * 3)
#define SD_BMP_FILE_SIZE   (54U + (uint32_t)SD_BMP_ROW_SIZE * CAMERA_TEST_HEIGHT)

static FATFS s_fs;
static FIL s_file;
static DIR s_dir;
static FILINFO s_finfo;
static char s_read_buf[128];
static uint8_t s_bmp_row[SD_BMP_ROW_SIZE];
static uint8_t s_sector_buf[512];
static bool s_mounted;
static uint32_t s_total_mb;
static uint32_t s_free_mb;
static uint32_t s_cluster_kb;

static void sdcard_dump_boot_sector(void)
{
    DRESULT dr = disk_read(DISK_NUMBER_SDIO_SD, s_sector_buf, 0, 1);
    BK_LOGI(TAG, "disk_read(0) res=%d data:", dr);
    for (uint32_t i = 0; i < 32; i++) {
        BK_LOG_RAW("%02X", s_sector_buf[i]);
    }
    BK_LOG_RAW(" sig=%02X%02X\r\n", s_sector_buf[510], s_sector_buf[511]);
    BK_LOGI(TAG, "sector0 strings: fs_type@0x52=%.8s @0x82=%.8s\r\n",
            (const char *)&s_sector_buf[0x52], (const char *)&s_sector_buf[0x82]);
    BK_LOGI(TAG, "sector0 mbr entries: 0:%02X/%02X/%08X 1:%02X/%02X/%08X\r\n",
            s_sector_buf[446 + 4], s_sector_buf[446 + 5],
            (unsigned int)(s_sector_buf[446 + 8] | (s_sector_buf[446 + 9] << 8) |
                           (s_sector_buf[446 + 10] << 16) | (s_sector_buf[446 + 11] << 24)),
            s_sector_buf[462 + 4], s_sector_buf[462 + 5],
            (unsigned int)(s_sector_buf[462 + 8] | (s_sector_buf[462 + 9] << 8) |
                           (s_sector_buf[462 + 10] << 16) | (s_sector_buf[462 + 11] << 24)));
}

static void sdcard_list_root(void)
{
    FRESULT fr = f_opendir(&s_dir, "1:/");
    if (fr != FR_OK) {
        BK_LOGW(TAG, "opendir root failed: %d\r\n", fr);
        return;
    }

    BK_LOGI(TAG, "root directory:\r\n");
    uint32_t count = 0;
    while (count < 12) {
        fr = f_readdir(&s_dir, &s_finfo);
        if (fr != FR_OK) {
            BK_LOGW(TAG, "readdir failed: %d\r\n", fr);
            break;
        }
        if (s_finfo.fname[0] == '\0') {
            break;
        }
        BK_LOGI(TAG, "  %s%s size=%lu\r\n", s_finfo.fname,
                (s_finfo.fattrib & AM_DIR) ? "/" : "",
                (unsigned long)s_finfo.fsize);
        count++;
    }
    f_closedir(&s_dir);
}

static void sdcard_file_test(void)
{
    UINT bw = 0;
    UINT br = 0;

    FRESULT fr = f_open(&s_file, SD_TEST_PATH, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        BK_LOGE(TAG, "open write failed: %d\r\n", fr);
        return;
    }

    fr = f_write(&s_file, SD_TEST_TEXT, (UINT)strlen(SD_TEST_TEXT), &bw);
    FRESULT close_fr = f_close(&s_file);
    BK_LOGI(TAG, "write \"%s\" fr=%d bw=%u close=%d\r\n",
            SD_TEST_PATH, fr, (unsigned int)bw, close_fr);

    memset(s_read_buf, 0, sizeof(s_read_buf));
    fr = f_open(&s_file, SD_TEST_PATH, FA_READ);
    if (fr != FR_OK) {
        BK_LOGE(TAG, "open read failed: %d\r\n", fr);
        return;
    }

    fr = f_read(&s_file, s_read_buf, sizeof(s_read_buf) - 1, &br);
    close_fr = f_close(&s_file);
    bool match = (fr == FR_OK) &&
                 (br == strlen(SD_TEST_TEXT)) &&
                 (memcmp(s_read_buf, SD_TEST_TEXT, br) == 0);
    BK_LOGI(TAG, "read \"%s\" fr=%d br=%u close=%d verify=%s\r\n",
            SD_TEST_PATH, fr, (unsigned int)br, close_fr,
            match ? "OK" : "FAIL");
}

static void bmp_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void bmp_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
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

static void yuv_pair_to_bgr(uint8_t *dst0, uint8_t *dst1,
                            int y0, int y1, int u, int v)
{
    int r0 = y0 + ((1436 * v) >> 10);
    int g0 = y0 - ((352 * u + 731 * v) >> 10);
    int b0 = y0 + ((1814 * u) >> 10);
    int r1 = y1 + ((1436 * v) >> 10);
    int g1 = y1 - ((352 * u + 731 * v) >> 10);
    int b1 = y1 + ((1814 * u) >> 10);

    dst0[0] = clamp_u8(b0);
    dst0[1] = clamp_u8(g0);
    dst0[2] = clamp_u8(r0);
    dst1[0] = clamp_u8(b1);
    dst1[1] = clamp_u8(g1);
    dst1[2] = clamp_u8(r1);
}

static bool sdcard_save_camera_bmp(const char *path, const uint8_t *yuyv,
                                   uint32_t *out_size)
{
    uint8_t header[54] = {0};
    UINT written = 0;
    bool ok = true;

    header[0] = 'B';
    header[1] = 'M';
    bmp_put_le32(&header[2], SD_BMP_FILE_SIZE);
    bmp_put_le32(&header[10], 54);
    bmp_put_le32(&header[14], 40);
    bmp_put_le32(&header[18], CAMERA_TEST_WIDTH);
    bmp_put_le32(&header[22], CAMERA_TEST_HEIGHT);
    bmp_put_le16(&header[26], 1);
    bmp_put_le16(&header[28], 24);
    bmp_put_le32(&header[34], SD_BMP_ROW_SIZE * CAMERA_TEST_HEIGHT);
    bmp_put_le32(&header[38], 2835);
    bmp_put_le32(&header[42], 2835);

    FRESULT fr = f_open(&s_file, path, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        BK_LOGE(TAG, "open %s failed: %d\r\n", path, fr);
        return false;
    }

    fr = f_write(&s_file, header, sizeof(header), &written);
    if (fr != FR_OK || written != sizeof(header)) {
        BK_LOGE(TAG, "write BMP header failed: fr=%d written=%u\r\n",
                fr, (unsigned int)written);
        ok = false;
    }

    for (int y = CAMERA_TEST_HEIGHT - 1; ok && y >= 0; y--) {
        const uint8_t *src = yuyv + (uint32_t)y * CAMERA_TEST_WIDTH * 2;
        for (uint32_t x = 0; x < CAMERA_TEST_WIDTH; x += 2) {
            /* YUV_BUF stores GC2145 YUYV as big-endian halfwords (UYVY bytes):
             * [U, Y0, V, Y1]. */
            int u = (int)src[0] - 128;
            int y0 = src[1];
            int v = (int)src[2] - 128;
            int y1 = src[3];
            src += 4;
            yuv_pair_to_bgr(&s_bmp_row[x * 3], &s_bmp_row[(x + 1) * 3],
                            y0, y1, u, v);
        }
        fr = f_write(&s_file, s_bmp_row, sizeof(s_bmp_row), &written);
        if (fr != FR_OK || written != sizeof(s_bmp_row)) {
            BK_LOGE(TAG, "write BMP row %d failed: fr=%d written=%u\r\n",
                    y, fr, (unsigned int)written);
            ok = false;
        }
    }

    FRESULT close_fr = f_close(&s_file);
    if (close_fr != FR_OK) {
        BK_LOGE(TAG, "close %s failed: %d\r\n", path, close_fr);
        ok = false;
    }

    if (ok) {
        fr = f_stat(path, &s_finfo);
        uint32_t size = (uint32_t)s_finfo.fsize;
        BK_LOGI(TAG, "saved %s size=%lu (%ux%u 24-bit BMP) fr=%d\r\n",
                path, (unsigned long)size,
                (unsigned int)CAMERA_TEST_WIDTH, (unsigned int)CAMERA_TEST_HEIGHT, fr);
        if (out_size != NULL) {
            *out_size = size;
        }
    }
    return ok;
}

bool sdcard_test_is_mounted(void)
{
    return s_mounted;
}

void sdcard_test_get_usage(uint32_t *total_mb, uint32_t *free_mb, uint32_t *cluster_kb)
{
    /* Cached at mount time: f_getfree() scans the whole FAT32 table (~7.6 MB on
     * a 30 GB card), too slow to run on every HTTP status poll. */
    if (total_mb != NULL) {
        *total_mb = s_total_mb;
    }
    if (free_mb != NULL) {
        *free_mb = s_free_mb;
    }
    if (cluster_kb != NULL) {
        *cluster_kb = s_cluster_kb;
    }
}

bk_err_t sdcard_test_capture_bmp(const char *filename, uint32_t *out_size)
{
    char path[64];
    const char *name = filename;

    if (!s_mounted) {
        BK_LOGE(TAG, "capture: SD not mounted\r\n");
        return BK_FAIL;
    }
    if (!camera_test_is_ready()) {
        BK_LOGE(TAG, "capture: camera not ready\r\n");
        return BK_FAIL;
    }
    if (name == NULL || name[0] == '\0') {
        name = SD_DEFAULT_CAPTURE_NAME;
    }
    size_t name_len = strlen(name);
    if (name_len > 40) {
        return BK_FAIL;
    }
    for (size_t i = 0; i < name_len; i++) {
        char c = name[i];
        bool ok_char = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok_char) {
            return BK_FAIL;
        }
    }
    snprintf(path, sizeof(path), "1:/%s", name);

    if (!camera_test_capture_frame(2000)) {
        BK_LOGE(TAG, "capture: timeout\r\n");
        return BK_FAIL;
    }
    const uint8_t *yuyv = camera_test_get_capture_yuyv();
    if (yuyv == NULL) {
        return BK_FAIL;
    }
    return sdcard_save_camera_bmp(path, yuyv, out_size) ? BK_OK : BK_FAIL;
}

uint32_t sdcard_test_list_text(char *out, uint32_t out_len)
{
    uint32_t used = 0;
    if (out == NULL || out_len == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!s_mounted) {
        int n = snprintf(out, out_len, "SD card not mounted\n");
        return (n > 0) ? (uint32_t)n : 0;
    }

    FRESULT fr = f_opendir(&s_dir, "1:/");
    if (fr != FR_OK) {
        int n = snprintf(out, out_len, "opendir failed: %d\n", fr);
        return (n > 0) ? (uint32_t)n : 0;
    }

    uint32_t count = 0;
    while (count < 32 && used + 1 < out_len) {
        fr = f_readdir(&s_dir, &s_finfo);
        if (fr != FR_OK || s_finfo.fname[0] == '\0') {
            break;
        }
        int n = snprintf(out + used, out_len - used, "%s%s\t%lu\n",
                         s_finfo.fname,
                         (s_finfo.fattrib & AM_DIR) ? "/" : "",
                         (unsigned long)s_finfo.fsize);
        if (n <= 0 || (uint32_t)n >= out_len - used) {
            break;
        }
        used += (uint32_t)n;
        count++;
    }
    f_closedir(&s_dir);
    return used;
}

bk_err_t sdcard_test_start(void)
{
    s_mounted = false;
    BK_LOGI(TAG, "SDIO test start (4-bit): CLK=P14 CMD=P15 D0..D3=P16..P19 DET=P5\r\n");
    BK_LOGI(TAG, "SD_DET(P5)=%u (%s)\r\n",
            (unsigned int)bk_gpio_get_input(GPIO_5),
            bk_gpio_get_input(GPIO_5) ? "no card" : "card inserted");

    FRESULT fr = f_mount(&s_fs, SD_VOLUME_STR, 1);
    BK_LOGI(TAG, "f_mount(\"1:\") ret=%d\r\n", fr);

    sd_card_info_t info = {0};
    bk_err_t info_ret = bk_sd_card_get_card_info(&info);
    uint32_t sectors = bk_sd_card_get_card_size();
    BK_LOGI(TAG, "card info ret=%d type=%u ver=%u class=0x%x sectors=%u (%u MB) state=%u\r\n",
            info_ret, (unsigned int)info.card_type, (unsigned int)info.card_version,
            (unsigned int)info.class, (unsigned int)sectors,
            (unsigned int)(sectors / 2048), (unsigned int)bk_sd_card_get_card_state());

    if (fr != FR_OK) {
        BK_LOGE(TAG, "SD card mount failed: %d\r\n", fr);
        sdcard_dump_boot_sector();
        return BK_FAIL;
    }

    s_mounted = true;
    DWORD free_clusters = 0;
    FATFS *pfs = NULL;
    fr = f_getfree(SD_VOLUME_STR, &free_clusters, &pfs);
    if (fr == FR_OK) {
        uint64_t total_bytes = (uint64_t)(s_fs.n_fatent - 2) * s_fs.csize * s_fs.ssize;
        uint64_t free_bytes = (uint64_t)free_clusters * s_fs.csize * s_fs.ssize;
        s_total_mb = (uint32_t)(total_bytes >> 20);
        s_free_mb = (uint32_t)(free_bytes >> 20);
        s_cluster_kb = (uint32_t)(((uint64_t)s_fs.csize * s_fs.ssize) >> 10);
        BK_LOGI(TAG, "fs total=%u MB free=%u MB cluster=%u KB\r\n",
                (unsigned int)s_total_mb, (unsigned int)s_free_mb,
                (unsigned int)s_cluster_kb);
    } else {
        BK_LOGW(TAG, "f_getfree failed: %d\r\n", fr);
    }

    sdcard_list_root();
    sdcard_file_test();

    if (camera_test_is_ready()) {
        uint32_t size = 0;
        if (sdcard_test_capture_bmp(SD_DEFAULT_CAPTURE_NAME, &size) != BK_OK) {
            BK_LOGE(TAG, "camera BMP save failed\r\n");
        }
    } else {
        BK_LOGW(TAG, "camera not ready, skip capture\r\n");
    }

    BK_LOGI(TAG, "SDIO test done\r\n");
    return BK_OK;
}
