#include "control_panel.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <components/log.h>
#include <components/netif.h>
#include <components/system.h>
#include <lwip/inet.h>
#include <lwip/sockets.h>
#include <os/os.h>
#include <modules/wifi.h>
#include "wifi_api.h"

#include "camera_test.h"
#include "control_panel_ui.h"
#include "sdcard_test.h"
#include "yuv_layout.h"

#define TAG "TARS_NET"

#define CP_AP_SSID_PREFIX   "TARS"
#define CP_AP_PASSWORD      "tars12345"
#define CP_AP_CHANNEL       6
#define CP_AP_IP            "192.168.10.1"
#define CP_AP_MASK          "255.255.255.0"
#define CP_AP_GW            "192.168.10.1"
#define CP_HTTP_PORT        80

#define CP_REQ_BUF_SIZE     2048
#define CP_RESP_BUF_SIZE    2048
#define CP_FILES_BUF_SIZE   2048
#define CP_BMP_ROW_SIZE     (CAMERA_TEST_WIDTH * 3)

static char s_ssid[WIFI_SSID_STR_LEN];
static char s_ip[NETIF_IP4_STR_LEN];
static volatile bool s_started;
static volatile bool s_reboot_pending;
static uint32_t s_capture_seq;

static char s_req[CP_REQ_BUF_SIZE];
static char s_resp[CP_RESP_BUF_SIZE];
static char s_files[CP_FILES_BUF_SIZE];
static char s_hdr[256];
static uint8_t s_bmp_row[CP_BMP_ROW_SIZE];

static void trim_inplace(char *s)
{
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
    size_t n = strlen(s);
    while (n > 0) {
        char c = s[n - 1];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            break;
        }
        s[--n] = '\0';
    }
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static void url_decode_n(const char *src, size_t len, char *dst, size_t dst_len)
{
    size_t i = 0;
    size_t o = 0;

    if (dst_len == 0) {
        return;
    }
    while (i < len && o + 1 < dst_len) {
        char c = src[i++];
        if (c == '+') {
            dst[o++] = ' ';
        } else if (c == '%' && (i + 1) < len) {
            int hi = hex_val(src[i]);
            int lo = hex_val(src[i + 1]);
            if (hi >= 0 && lo >= 0) {
                dst[o++] = (char)((hi << 4) | lo);
                i += 2;
            } else {
                dst[o++] = c;
            }
        } else {
            dst[o++] = c;
        }
    }
    dst[o] = '\0';
}

static bool query_get_param(const char *query, const char *key, char *out, size_t out_len, bool decode)
{
    size_t key_len;
    const char *p;

    if (query == NULL || key == NULL || out == NULL || out_len == 0) {
        return false;
    }
    key_len = strlen(key);
    p = query;
    while (*p != '\0') {
        const char *amp = strchr(p, '&');
        size_t len = (amp != NULL) ? (size_t)(amp - p) : strlen(p);
        if (len > key_len && strncmp(p, key, key_len) == 0 && p[key_len] == '=') {
            const char *val = p + key_len + 1;
            size_t vlen = len - key_len - 1;
            if (decode) {
                url_decode_n(val, vlen, out, out_len);
            } else {
                if (vlen >= out_len) {
                    vlen = out_len - 1;
                }
                memcpy(out, val, vlen);
                out[vlen] = '\0';
            }
            return true;
        }
        if (amp == NULL) {
            break;
        }
        p = amp + 1;
    }
    return false;
}

static bool ci_starts_with(const char *s, const char *prefix)
{
    while (*prefix != '\0') {
        char a = *s++;
        char b = *prefix++;
        if (a >= 'A' && a <= 'Z') {
            a = (char)(a - 'A' + 'a');
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

static size_t find_content_length(const char *req, const char *hdr_end)
{
    const char *p = strstr(req, "\r\n");

    while (p != NULL && p < hdr_end) {
        const char *line = p + 2;
        if (line >= hdr_end) {
            break;
        }
        if (ci_starts_with(line, "content-length:")) {
            size_t v = 0;
            line += 15;
            while (line < hdr_end && (*line == ' ' || *line == '\t')) {
                line++;
            }
            while (line < hdr_end && *line >= '0' && *line <= '9') {
                v = v * 10 + (size_t)(*line - '0');
                if (v > 1000000U) {
                    return 1000001U;
                }
                line++;
            }
            return v;
        }
        p = strstr(line, "\r\n");
    }
    return 0;
}

static bool http_send_all(int fd, const void *data, size_t len)
{
    const char *p = (const char *)data;

    while (len > 0) {
        int n = send(fd, p, len, 0);
        if (n > 0) {
            p += n;
            len -= (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

static bool http_send_response(int fd, int code, const char *reason, const char *ctype,
                               const void *body, size_t body_len)
{
    int n = snprintf(s_hdr, sizeof(s_hdr),
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %u\r\n"
                     "Cache-Control: no-store\r\n"
                     "Connection: close\r\n\r\n",
                     code, reason, ctype, (unsigned int)body_len);
    if (n <= 0 || (size_t)n >= sizeof(s_hdr)) {
        return false;
    }
    if (!http_send_all(fd, s_hdr, (size_t)n)) {
        return false;
    }
    if (body != NULL && body_len > 0) {
        return http_send_all(fd, body, body_len);
    }
    return true;
}

static void http_send_text(int fd, int code, const char *reason, const char *text)
{
    size_t len = (text != NULL) ? strlen(text) : 0;
    (void)http_send_response(fd, code, reason, "text/plain; charset=utf-8", text, len);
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

static void out_printf(char *out, size_t out_len, size_t *used, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (*used + 1 >= out_len) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(out + *used, out_len - *used, fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t add = (size_t)n;
        if (add >= out_len - *used) {
            add = out_len - *used - 1;
        }
        *used += add;
    }
}

static void handle_status(int fd)
{
    uint32_t total_mb = 0;
    uint32_t free_mb = 0;
    uint32_t cluster_kb = 0;
    int n;

    sdcard_test_get_usage(&total_mb, &free_mb, &cluster_kb);
    n = snprintf(s_resp, sizeof(s_resp),
                 "{\"camera_ready\":%s,"
                 "\"camera_frame\":%s,"
                 "\"fps\":%u,"
                 "\"frames\":%u,"
                 "\"sd_mounted\":%s,"
                 "\"sd_total_mb\":%u,"
                 "\"sd_free_mb\":%u,"
                 "\"sd_cluster_kb\":%u,"
                 "\"ap_ssid\":\"%s\","
                 "\"ap_ip\":\"%s\","
                 "\"yuv_layout\":\"%s\","
                 "\"yuv_layout_detected\":\"%s\","
                 "\"yuv_layout_override\":\"%s\","
                 "\"uptime_ms\":%u}\n",
                 camera_test_is_ready() ? "true" : "false",
                 camera_test_has_frame() ? "true" : "false",
                 (unsigned int)camera_test_get_fps(),
                 (unsigned int)camera_test_get_frame_count(),
                 sdcard_test_is_mounted() ? "true" : "false",
                 (unsigned int)total_mb,
                 (unsigned int)free_mb,
                 (unsigned int)cluster_kb,
                 s_ssid,
                 s_ip,
                 yuv_layout_name(yuv_layout_active()),
                 yuv_layout_name(yuv_layout_auto_detected()),
                 yuv_layout_name(yuv_layout_override()),
                 (unsigned int)rtos_get_time());
    if (n > 0) {
        if ((size_t)n >= sizeof(s_resp)) {
            n = (int)sizeof(s_resp) - 1;
        }
        (void)http_send_response(fd, 200, "OK", "application/json", s_resp, (size_t)n);
    }
}

static void handle_files(int fd)
{
    uint32_t n = sdcard_test_list_text(s_files, sizeof(s_files));
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8", s_files, n);
}

static bool send_bmp_snapshot(int fd, int step, yuv_layout_t layout)
{
    const uint8_t *yuyv = camera_test_get_capture_yuyv();
    uint8_t hdr[54] = {0};
    uint32_t w;
    uint32_t h;
    uint32_t row_size;
    uint32_t file_size;
    uint32_t out_pairs;
    int n;

    if (yuyv == NULL) {
        return false;
    }
    w = CAMERA_TEST_WIDTH / (uint32_t)step;
    h = CAMERA_TEST_HEIGHT / (uint32_t)step;
    row_size = w * 3U;
    file_size = 54U + row_size * h;

    hdr[0] = 'B';
    hdr[1] = 'M';
    bmp_put_le32(&hdr[2], file_size);
    bmp_put_le32(&hdr[10], 54);
    bmp_put_le32(&hdr[14], 40);
    bmp_put_le32(&hdr[18], w);
    bmp_put_le32(&hdr[22], h);
    bmp_put_le16(&hdr[26], 1);
    bmp_put_le16(&hdr[28], 24);
    bmp_put_le32(&hdr[34], row_size * h);
    bmp_put_le32(&hdr[38], 2835);
    bmp_put_le32(&hdr[42], 2835);

    n = snprintf(s_hdr, sizeof(s_hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: image/bmp\r\n"
                 "Content-Length: %u\r\n"
                 "Cache-Control: no-store\r\n"
                 "Connection: close\r\n\r\n",
                 (unsigned int)file_size);
    if (n <= 0 || (size_t)n >= sizeof(s_hdr)) {
        return false;
    }
    if (!http_send_all(fd, s_hdr, (size_t)n)) {
        return false;
    }
    if (!http_send_all(fd, hdr, sizeof(hdr))) {
        return false;
    }

    out_pairs = w / 2U;
    for (uint32_t oy = 0; oy < h; oy++) {
        uint32_t sy = (h - 1U - oy) * (uint32_t)step;
        const uint8_t *src_row = yuyv + (size_t)sy * CAMERA_TEST_WIDTH * 2U;
        uint8_t *dst = s_bmp_row;
        for (uint32_t k = 0; k < out_pairs; k++) {
            const uint8_t *p = src_row + (size_t)k * (uint32_t)step * 4U;
            yuv_pair_to_bgr_layout(dst, dst + 3, p, layout);
            dst += 6;
        }
        if (!http_send_all(fd, s_bmp_row, row_size)) {
            return false;
        }
    }
    return true;
}

static void handle_snapshot(int fd, const char *query)
{
    int step = 2;
    char sz[16];
    char fmt[16];
    const char *fmt_name = NULL;
    yuv_layout_t layout;

    if (!camera_test_is_ready()) {
        http_send_text(fd, 503, "Service Unavailable", "camera not ready\n");
        return;
    }
    if (query_get_param(query, "size", sz, sizeof(sz), false)) {
        if (strcmp(sz, "640") == 0 || strcmp(sz, "full") == 0) {
            step = 1;
        } else if (strcmp(sz, "160") == 0) {
            step = 4;
        } else {
            step = 2;
        }
    }
    if (query_get_param(query, "fmt", fmt, sizeof(fmt), false)) {
        fmt_name = fmt;
    }
    layout = yuv_layout_resolve(fmt_name);
    if (!camera_test_capture_frame(1500)) {
        http_send_text(fd, 503, "Service Unavailable", "camera capture timeout\n");
        return;
    }
    (void)send_bmp_snapshot(fd, step, layout);
}

static int build_yuvstats(char *out, size_t out_len)
{
    yuv_stats_t st;
    const uint8_t *yuyv;
    const uint8_t *row;
    const uint8_t *sp;
    char sample[33];
    static const char hex[] = "0123456789abcdef";
    int n;

    if (out == NULL || out_len == 0) {
        return -1;
    }
    if (!camera_test_is_ready()) {
        n = snprintf(out, out_len, "ERR: camera not ready\n");
        return n;
    }
    if (!camera_test_capture_frame(1500)) {
        n = snprintf(out, out_len, "ERR: camera capture timeout\n");
        return n;
    }
    yuyv = camera_test_get_capture_yuyv();
    if (yuyv == NULL) {
        n = snprintf(out, out_len, "ERR: no capture frame\n");
        return n;
    }
    memset(&st, 0, sizeof(st));
    yuv_layout_analyze(yuyv, CAMERA_TEST_WIDTH, CAMERA_TEST_HEIGHT, &st, true);
    row = yuyv + (size_t)(CAMERA_TEST_HEIGHT / 2U) * CAMERA_TEST_WIDTH * 2U;
    sp = row + 640U;
    for (int i = 0; i < 16; i++) {
        sample[i * 2] = hex[sp[i] >> 4];
        sample[i * 2 + 1] = hex[sp[i] & 0x0F];
    }
    sample[32] = '\0';
    n = snprintf(out, out_len,
                 "{\"active\":\"%s\",\"auto\":\"%s\",\"override\":\"%s\",\"detected\":\"%s\","
                 "\"diff\":[%u,%u,%u,%u],"
                 "\"mean\":[%u,%u,%u,%u],"
                 "\"min\":[%u,%u,%u,%u],"
                 "\"max\":[%u,%u,%u,%u],"
                 "\"sample_row\":%u,\"sample_offset\":640,\"sample_hex\":\"%s\"}",
                 yuv_layout_name(yuv_layout_active()),
                 yuv_layout_name(yuv_layout_auto_detected()),
                 yuv_layout_name(yuv_layout_override()),
                 yuv_layout_name(st.detected),
                 (unsigned int)st.diff[0], (unsigned int)st.diff[1],
                 (unsigned int)st.diff[2], (unsigned int)st.diff[3],
                 (unsigned int)st.mean[0], (unsigned int)st.mean[1],
                 (unsigned int)st.mean[2], (unsigned int)st.mean[3],
                 (unsigned int)st.min[0], (unsigned int)st.min[1],
                 (unsigned int)st.min[2], (unsigned int)st.min[3],
                 (unsigned int)st.max[0], (unsigned int)st.max[1],
                 (unsigned int)st.max[2], (unsigned int)st.max[3],
                 (unsigned int)(CAMERA_TEST_HEIGHT / 2U), sample);
    if (n > 0) {
        if ((size_t)n >= out_len) {
            n = (int)out_len - 1;
        }
        BK_LOGI(TAG, "yuvstats: %s\r\n", out);
    }
    return n;
}

static void handle_yuvstats(int fd)
{
    int n = build_yuvstats(s_resp, sizeof(s_resp));
    if (n < 0) {
        http_send_text(fd, 500, "Internal Server Error", "yuvstats failed\n");
        return;
    }
    if (strncmp(s_resp, "ERR:", 4) == 0) {
        http_send_text(fd, 503, "Service Unavailable", s_resp);
        return;
    }
    (void)http_send_response(fd, 200, "OK", "application/json", s_resp, (size_t)n);
}

static void diag_reg_group(char *out, size_t out_len, size_t *used,
                           const char *label, uint8_t page,
                           const uint8_t *regs, size_t count)
{
    char line[320];
    int pos = snprintf(line, sizeof(line), "%s:", label);

    if (pos < 0) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        uint8_t val = 0;
        int add;
        if (camera_test_read_reg(page, regs[i], &val) == BK_OK) {
            add = snprintf(line + pos, sizeof(line) - (size_t)pos, " %02X=%02X",
                           regs[i], val);
        } else {
            add = snprintf(line + pos, sizeof(line) - (size_t)pos, " %02X=??",
                           regs[i]);
        }
        if (add <= 0 || (size_t)(pos + add) >= sizeof(line)) {
            break;
        }
        pos += add;
    }
    BK_LOGI(TAG, "diag %s\r\n", line);
    out_printf(out, out_len, used, "%s\n", line);
}

static int build_diag(char *out, size_t out_len)
{
    static const uint8_t p0_regs[] = {
        0x80, 0x81, 0x82, 0x83, 0x84, 0x89, 0xad, 0xae, 0xaf,
        0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xc6, 0xc7,
    };
    static const uint8_t p1_regs[] = {
        0x01, 0x13, 0x14, 0x50, 0x51, 0x52, 0x53, 0x54, 0x56,
        0x58, 0x5b, 0x75, 0x76, 0x77, 0x78,
    };
    static const uint8_t p2_regs[] = {
        0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xda, 0xdb,
        0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9,
    };
    size_t used = 0;
    int n;

    if (out == NULL || out_len == 0) {
        return -1;
    }
    n = build_yuvstats(out, out_len);
    if (n < 0) {
        return n;
    }
    if (n > 0 && strncmp(out, "ERR:", 4) == 0) {
        return n;
    }
    if (n > 0) {
        if ((size_t)n >= out_len) {
            n = (int)out_len - 1;
        }
        used = (size_t)n;
        out_printf(out, out_len, &used, "\n");
    }
    if (camera_test_is_ready()) {
        diag_reg_group(out, out_len, &used, "P0", 0, p0_regs, sizeof(p0_regs));
        diag_reg_group(out, out_len, &used, "P1", 1, p1_regs, sizeof(p1_regs));
        diag_reg_group(out, out_len, &used, "P2", 2, p2_regs, sizeof(p2_regs));
        (void)camera_test_write_reg(0, 0xFE, 0x00); /* restore page 0 */
    }
    return (int)used;
}

static void handle_diag(int fd)
{
    int n = build_diag(s_resp, sizeof(s_resp));
    if (n < 0) {
        http_send_text(fd, 500, "Internal Server Error", "diag failed\n");
        return;
    }
    if (strncmp(s_resp, "ERR:", 4) == 0) {
        http_send_text(fd, 503, "Service Unavailable", s_resp);
        return;
    }
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8",
                             s_resp, (size_t)n);
}

static void capture_stats_line(const char *label, char *out, size_t out_len, size_t *used)
{
    const uint8_t *yuyv;
    yuv_stats_t st;

    if (!camera_test_capture_frame(1500)) {
        BK_LOGE(TAG, "%s: capture timeout\r\n", label);
        out_printf(out, out_len, used, "%s: ERR capture timeout\n", label);
        return;
    }
    yuyv = camera_test_get_capture_yuyv();
    if (yuyv == NULL) {
        out_printf(out, out_len, used, "%s: ERR no frame\n", label);
        return;
    }
    memset(&st, 0, sizeof(st));
    yuv_layout_analyze(yuyv, CAMERA_TEST_WIDTH, CAMERA_TEST_HEIGHT, &st, false);
    BK_LOGI(TAG, "%s: mean=[%u,%u,%u,%u] min=[%u,%u,%u,%u] max=[%u,%u,%u,%u] diff=[%u,%u,%u,%u]\r\n",
            label,
            (unsigned int)st.mean[0], (unsigned int)st.mean[1],
            (unsigned int)st.mean[2], (unsigned int)st.mean[3],
            (unsigned int)st.min[0], (unsigned int)st.min[1],
            (unsigned int)st.min[2], (unsigned int)st.min[3],
            (unsigned int)st.max[0], (unsigned int)st.max[1],
            (unsigned int)st.max[2], (unsigned int)st.max[3],
            (unsigned int)st.diff[0], (unsigned int)st.diff[1],
            (unsigned int)st.diff[2], (unsigned int)st.diff[3]);
    out_printf(out, out_len, used,
               "%s: mean=[%u,%u,%u,%u] min=[%u,%u,%u,%u] max=[%u,%u,%u,%u] diff=[%u,%u,%u,%u]\n",
               label,
               (unsigned int)st.mean[0], (unsigned int)st.mean[1],
               (unsigned int)st.mean[2], (unsigned int)st.mean[3],
               (unsigned int)st.min[0], (unsigned int)st.min[1],
               (unsigned int)st.min[2], (unsigned int)st.min[3],
               (unsigned int)st.max[0], (unsigned int)st.max[1],
               (unsigned int)st.max[2], (unsigned int)st.max[3],
               (unsigned int)st.diff[0], (unsigned int)st.diff[1],
               (unsigned int)st.diff[2], (unsigned int)st.diff[3]);
}

static void hwtest_pattern(const char *name, uint8_t pattern, char *out, size_t out_len,
                           size_t *used)
{
    char label[32];

    (void)camera_test_write_reg(0, 0x8D, pattern);
    rtos_delay_milliseconds(400);
    snprintf(label, sizeof(label), "hwtest %s", name);
    capture_stats_line(label, out, out_len, used);
}

static int build_hwtest(char *out, size_t out_len)
{
    static const struct {
        const char *name;
        uint8_t pattern;
    } patterns[] = {
        {"white", 0x48},
        {"red", 0x58},
        {"green", 0x68},
        {"magenta", 0xA8},
    };
    uint8_t save_8c = 0;
    uint8_t save_8d = 0;
    size_t used = 0;
    int n;

    if (out == NULL || out_len == 0) {
        return -1;
    }
    if (!camera_test_is_ready()) {
        n = snprintf(out, out_len, "ERR: camera not ready\n");
        return n;
    }
    out[0] = '\0';
    (void)camera_test_read_reg(0, 0x8C, &save_8c);
    (void)camera_test_read_reg(0, 0x8D, &save_8d);
    /* Enable GC2145 test image (after EEINTP, UXGA mode). */
    (void)camera_test_write_reg(0, 0x8C, 0x09);
    rtos_delay_milliseconds(400);
    for (size_t i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
        hwtest_pattern(patterns[i].name, patterns[i].pattern, out, out_len, &used);
    }
    /* Restore normal sensor operation. */
    (void)camera_test_write_reg(0, 0x8C, save_8c);
    (void)camera_test_write_reg(0, 0x8D, save_8d);
    (void)camera_test_write_reg(0, 0xFE, 0x00);
    rtos_delay_milliseconds(300);
    BK_LOGI(TAG, "hwtest done, sensor test pattern disabled\r\n");
    out_printf(out, out_len, &used, "hwtest done; sensor restored\n");
    return (int)used;
}

static void handle_hwtest(int fd)
{
    int n = build_hwtest(s_resp, sizeof(s_resp));
    if (n < 0) {
        http_send_text(fd, 500, "Internal Server Error", "hwtest failed\n");
        return;
    }
    if (strncmp(s_resp, "ERR:", 4) == 0) {
        http_send_text(fd, 503, "Service Unavailable", s_resp);
        return;
    }
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8",
                             s_resp, (size_t)n);
}

static int build_wbtest(char *out, size_t out_len)
{
    static const struct {
        const char *label;
        uint8_t r_ratio;
        uint8_t g_ratio;
        uint8_t b_ratio;
        bool awb_on;
    } cases[] = {
        {"wbtest awb_auto", 0, 0, 0, true},
        {"wbtest manual_1.0_1.0_1.0", 0x80, 0x80, 0x80, false},
        {"wbtest manual_1.5_1.0_1.5", 0xC0, 0x80, 0xC0, false},
        {"wbtest manual_2.0_1.0_2.0", 0xFF, 0x80, 0xFF, false},
    };
    uint8_t save_82 = 0xFA;
    uint8_t save_ad = 0x80;
    uint8_t save_ae = 0x80;
    uint8_t save_af = 0x80;
    size_t used = 0;
    int n;

    if (out == NULL || out_len == 0) {
        return -1;
    }
    if (!camera_test_is_ready()) {
        n = snprintf(out, out_len, "ERR: camera not ready\n");
        return n;
    }
    out[0] = '\0';
    (void)camera_test_read_reg(0, 0x82, &save_82);
    (void)camera_test_read_reg(0, 0xAD, &save_ad);
    (void)camera_test_read_reg(0, 0xAE, &save_ae);
    (void)camera_test_read_reg(0, 0xAF, &save_af);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (cases[i].awb_on) {
            (void)camera_test_write_reg(0, 0x82, save_82);
        } else {
            (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 & ~0x02U));
            (void)camera_test_write_reg(0, 0xAD, cases[i].r_ratio);
            (void)camera_test_write_reg(0, 0xAE, cases[i].g_ratio);
            (void)camera_test_write_reg(0, 0xAF, cases[i].b_ratio);
        }
        rtos_delay_milliseconds(350);
        capture_stats_line(cases[i].label, out, out_len, &used);
    }
    (void)camera_test_write_reg(0, 0x82, save_82);
    (void)camera_test_write_reg(0, 0xAD, save_ad);
    (void)camera_test_write_reg(0, 0xAE, save_ae);
    (void)camera_test_write_reg(0, 0xAF, save_af);
    (void)camera_test_write_reg(0, 0xFE, 0x00);
    rtos_delay_milliseconds(300);
    BK_LOGI(TAG, "wbtest done, sensor AWB/ratios restored\r\n");
    out_printf(out, out_len, &used, "wbtest done; sensor restored\n");
    return (int)used;
}

static void handle_wbtest(int fd)
{
    int n = build_wbtest(s_resp, sizeof(s_resp));
    if (n < 0) {
        http_send_text(fd, 500, "Internal Server Error", "wbtest failed\n");
        return;
    }
    if (strncmp(s_resp, "ERR:", 4) == 0) {
        http_send_text(fd, 503, "Service Unavailable", s_resp);
        return;
    }
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8",
                             s_resp, (size_t)n);
}

static uint8_t isptest_read(uint8_t page, uint8_t reg)
{
    uint8_t v = 0;
    return (camera_test_read_reg(page, reg, &v) == BK_OK) ? v : 0xFF;
}

static void isptest_log_regs(const char *label)
{
    uint8_t p80 = isptest_read(0, 0x80);
    uint8_t p81 = isptest_read(0, 0x81);
    uint8_t p82 = isptest_read(0, 0x82);
    uint8_t p83 = isptest_read(0, 0x83);
    uint8_t p84 = isptest_read(0, 0x84);
    uint8_t p8c = isptest_read(0, 0x8C);
    uint8_t p8d = isptest_read(0, 0x8D);
    uint8_t pad = isptest_read(0, 0xAD);
    uint8_t pae = isptest_read(0, 0xAE);
    uint8_t paf = isptest_read(0, 0xAF);
    uint8_t pb3 = isptest_read(0, 0xB3);
    uint8_t pb4 = isptest_read(0, 0xB4);
    uint8_t pb5 = isptest_read(0, 0xB5);
    uint8_t pec = isptest_read(0, 0xEC);
    uint8_t ped = isptest_read(0, 0xED);
    uint8_t pee = isptest_read(0, 0xEE);
    uint8_t pef = isptest_read(0, 0xEF);
    uint8_t p163 = isptest_read(1, 0x63);
    uint8_t p174 = isptest_read(1, 0x74);
    uint8_t p175 = isptest_read(1, 0x75);
    uint8_t p2c0 = isptest_read(2, 0xC0);
    uint8_t p2d1 = isptest_read(2, 0xD1);
    uint8_t p2d2 = isptest_read(2, 0xD2);

    (void)camera_test_write_reg(0, 0xFE, 0x00); /* restore page 0 */
    BK_LOGI(TAG,
            "isptest regs %s: P0[80=%02X 81=%02X 82=%02X 83=%02X 84=%02X 8C=%02X 8D=%02X "
            "AD=%02X AE=%02X AF=%02X B3=%02X B4=%02X B5=%02X "
            "EC=%02X ED=%02X EE=%02X EF=%02X] "
            "P1[63=%02X 74=%02X 75=%02X] P2[C0=%02X D1=%02X D2=%02X]\r\n",
            label, p80, p81, p82, p83, p84, p8c, p8d,
            pad, pae, paf, pb3, pb4, pb5, pec, ped, pee, pef,
            p163, p174, p175, p2c0, p2d1, p2d2);
}

static int build_isptest(char *out, size_t out_len)
{
    static const struct {
        const char *name;
        uint8_t pattern;
    } patterns[] = {
        {"white", 0x48},
        {"red", 0x58},
        {"green", 0x68},
        {"magenta", 0xA8},
    };
    static const struct {
        const char *name;
        uint8_t mode_8c;
    } stages[] = {
        {"after_eeintp", 0x09}, /* datasheet P0:0x8C[0], after EEINTP */
        {"lsc", 0x0A},          /* datasheet P0:0x8C[1], LSC test image */
        {"input", 0x0C},        /* datasheet P0:0x8C[2], input test image */
    };
    uint8_t save_80 = 0x7F;
    uint8_t save_82 = 0xFA;
    uint8_t save_83 = 0x00;
    uint8_t save_84 = 0x02;
    uint8_t save_8c = 0x00;
    uint8_t save_8d = 0x01;
    uint8_t save_ad = 0x80;
    uint8_t save_ae = 0x80;
    uint8_t save_af = 0x80;
    uint8_t save_b3 = 0x40;
    uint8_t save_b4 = 0x40;
    uint8_t save_b5 = 0x40;
    uint8_t save_ec = 0x06;
    uint8_t save_ed = 0x04;
    uint8_t save_ee = 0x60;
    uint8_t save_ef = 0x90;
    char label[64];
    size_t used = 0;
    int n;

    if (out == NULL || out_len == 0) {
        return -1;
    }
    if (!camera_test_is_ready()) {
        n = snprintf(out, out_len, "ERR: camera not ready\n");
        return n;
    }
    out[0] = '\0';

    (void)camera_test_read_reg(0, 0x80, &save_80);
    (void)camera_test_read_reg(0, 0x82, &save_82);
    (void)camera_test_read_reg(0, 0x83, &save_83);
    (void)camera_test_read_reg(0, 0x84, &save_84);
    (void)camera_test_read_reg(0, 0x8C, &save_8c);
    (void)camera_test_read_reg(0, 0x8D, &save_8d);
    (void)camera_test_read_reg(0, 0xAD, &save_ad);
    (void)camera_test_read_reg(0, 0xAE, &save_ae);
    (void)camera_test_read_reg(0, 0xAF, &save_af);
    (void)camera_test_read_reg(0, 0xB3, &save_b3);
    (void)camera_test_read_reg(0, 0xB4, &save_b4);
    (void)camera_test_read_reg(0, 0xB5, &save_b5);
    (void)camera_test_read_reg(0, 0xEC, &save_ec);
    (void)camera_test_read_reg(0, 0xED, &save_ed);
    (void)camera_test_read_reg(0, 0xEE, &save_ee);
    (void)camera_test_read_reg(0, 0xEF, &save_ef);

    isptest_log_regs("baseline");
    capture_stats_line("isptest baseline real", out, out_len, &used);

    /* 1. Disable CC block: P0:0x80[5]. */
    (void)camera_test_write_reg(0, 0x80, (uint8_t)(save_80 & ~0x20U));
    rtos_delay_milliseconds(350);
    isptest_log_regs("cc_off");
    capture_stats_line("isptest cc_off real", out, out_len, &used);
    (void)camera_test_write_reg(0, 0x80, save_80);

    /* 2. Disable LSC block: P0:0x80[0]. */
    (void)camera_test_write_reg(0, 0x80, (uint8_t)(save_80 & ~0x01U));
    rtos_delay_milliseconds(350);
    isptest_log_regs("lsc_off");
    capture_stats_line("isptest lsc_off real", out, out_len, &used);
    (void)camera_test_write_reg(0, 0x80, save_80);

    /* 3. Disable AWB: P0:0x82[1]. */
    (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 & ~0x02U));
    rtos_delay_milliseconds(350);
    isptest_log_regs("awb_off");
    capture_stats_line("isptest awb_off real", out, out_len, &used);

    /* 4. With AWB off, test whether writing B3/B4/B5 changes RGB gains. */
    (void)camera_test_write_reg(0, 0xAD, 0x80);
    (void)camera_test_write_reg(0, 0xAE, 0x80);
    (void)camera_test_write_reg(0, 0xAF, 0x80);
    (void)camera_test_write_reg(0, 0xB3, 0x40);
    (void)camera_test_write_reg(0, 0xB4, 0x40);
    (void)camera_test_write_reg(0, 0xB5, 0x40);
    rtos_delay_milliseconds(350);
    isptest_log_regs("gains_reset");
    capture_stats_line("isptest gains_reset real", out, out_len, &used);

    /* Restore AWB/ratios before window test. */
    (void)camera_test_write_reg(0, 0xAD, save_ad);
    (void)camera_test_write_reg(0, 0xAE, save_ae);
    (void)camera_test_write_reg(0, 0xAF, save_af);
    (void)camera_test_write_reg(0, 0xB3, save_b3);
    (void)camera_test_write_reg(0, 0xB4, save_b4);
    (void)camera_test_write_reg(0, 0xB5, save_b5);
    (void)camera_test_write_reg(0, 0x82, save_82);

    /* 5. AWB measure window over the active 640x480 crop window:
     * crop is col=160..1456, row=120..1096; registers use full-array/8. */
    (void)camera_test_write_reg(0, 0xEC, 0x14);
    (void)camera_test_write_reg(0, 0xED, 0x0F);
    (void)camera_test_write_reg(0, 0xEE, 0xB6);
    (void)camera_test_write_reg(0, 0xEF, 0x89);
    rtos_delay_milliseconds(800);
    isptest_log_regs("awbwin_crop");
    capture_stats_line("isptest awbwin_crop real", out, out_len, &used);
    (void)camera_test_write_reg(0, 0xEC, save_ec);
    (void)camera_test_write_reg(0, 0xED, save_ed);
    (void)camera_test_write_reg(0, 0xEE, save_ee);
    (void)camera_test_write_reg(0, 0xEF, save_ef);
    (void)camera_test_write_reg(0, 0x80, save_80);
    (void)camera_test_write_reg(0, 0x82, save_82);
    (void)camera_test_write_reg(0, 0x83, save_83);
    rtos_delay_milliseconds(400);

    /* 6. Internal test images injected at all three datasheet tap points:
     * after EEINTP, after LSC, and at ISP input. If input/LSC patterns are
     * neutral but real frames are green, the fault is in the analog/optical
     * path; if input patterns are already green, it is in ISP/AWB/CC. */
    for (size_t s = 0; s < sizeof(stages) / sizeof(stages[0]); s++) {
        (void)camera_test_write_reg(0, 0x8C, stages[s].mode_8c);
        rtos_delay_milliseconds(400);
        isptest_log_regs(stages[s].name);
        for (size_t i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
            (void)camera_test_write_reg(0, 0x8D, patterns[i].pattern);
            rtos_delay_milliseconds(350);
            snprintf(label, sizeof(label), "isptest %s %s", stages[s].name, patterns[i].name);
            capture_stats_line(label, out, out_len, &used);
        }
    }

    (void)camera_test_write_reg(0, 0x8C, save_8c);
    (void)camera_test_write_reg(0, 0x8D, save_8d);
    (void)camera_test_write_reg(0, 0x80, save_80);
    (void)camera_test_write_reg(0, 0x82, save_82);
    (void)camera_test_write_reg(0, 0x83, save_83);
    (void)camera_test_write_reg(0, 0x84, save_84);
    (void)camera_test_write_reg(0, 0xAD, save_ad);
    (void)camera_test_write_reg(0, 0xAE, save_ae);
    (void)camera_test_write_reg(0, 0xAF, save_af);
    (void)camera_test_write_reg(0, 0xB3, save_b3);
    (void)camera_test_write_reg(0, 0xB4, save_b4);
    (void)camera_test_write_reg(0, 0xB5, save_b5);
    (void)camera_test_write_reg(0, 0xEC, save_ec);
    (void)camera_test_write_reg(0, 0xED, save_ed);
    (void)camera_test_write_reg(0, 0xEE, save_ee);
    (void)camera_test_write_reg(0, 0xEF, save_ef);
    (void)camera_test_write_reg(0, 0xFE, 0x00);
    rtos_delay_milliseconds(400);
    BK_LOGI(TAG, "isptest done, sensor registers restored\r\n");
    out_printf(out, out_len, &used, "isptest done; see serial log\n");
    return (int)used;
}

static void handle_isptest(int fd)
{
    int n = build_isptest(s_resp, sizeof(s_resp));
    if (n < 0) {
        http_send_text(fd, 500, "Internal Server Error", "isptest failed\n");
        return;
    }
    if (strncmp(s_resp, "ERR:", 4) == 0) {
        http_send_text(fd, 503, "Service Unavailable", s_resp);
        return;
    }
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8",
                             s_resp, (size_t)n);
}

static int build_awbtrack(char *out, size_t out_len)
{
    static const struct {
        const char *label;
        uint8_t r;
        uint8_t g;
        uint8_t b;
    } manual[] = {
        {"awbtrack manual R1.50 B1.75", 0x60, 0x40, 0x70},
        {"awbtrack manual R1.75 B2.50", 0x70, 0x40, 0xA0},
        {"awbtrack manual R2.50 B3.98", 0xA0, 0x40, 0xFF},
        {"awbtrack manual R3.98 B3.98", 0xFF, 0x40, 0xFF},
    };
    uint8_t save_82 = 0xFA;
    uint8_t save_ad = 0x80;
    uint8_t save_ae = 0x80;
    uint8_t save_af = 0x80;
    uint8_t save_b3 = 0x40;
    uint8_t save_b4 = 0x40;
    uint8_t save_b5 = 0x40;
    char label[64];
    size_t used = 0;
    int n;

    if (out == NULL || out_len == 0) {
        return -1;
    }
    if (!camera_test_is_ready()) {
        n = snprintf(out, out_len, "ERR: camera not ready\n");
        return n;
    }
    out[0] = '\0';

    (void)camera_test_read_reg(0, 0x82, &save_82);
    (void)camera_test_read_reg(0, 0xAD, &save_ad);
    (void)camera_test_read_reg(0, 0xAE, &save_ae);
    (void)camera_test_read_reg(0, 0xAF, &save_af);
    (void)camera_test_read_reg(0, 0xB3, &save_b3);
    (void)camera_test_read_reg(0, 0xB4, &save_b4);
    (void)camera_test_read_reg(0, 0xB5, &save_b5);

    /* Keep post-AWB user ratios at 1.0 to isolate B3/B4/B5. */
    (void)camera_test_write_reg(0, 0xAD, 0x80);
    (void)camera_test_write_reg(0, 0xAE, 0x80);
    (void)camera_test_write_reg(0, 0xAF, 0x80);

    /* AWB off, reset sensor RGB gains to 1.0 and sweep manual B3/B4/B5. */
    (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 & ~0x02U));
    (void)camera_test_write_reg(0, 0xB3, 0x40);
    (void)camera_test_write_reg(0, 0xB4, 0x40);
    (void)camera_test_write_reg(0, 0xB5, 0x40);
    rtos_delay_milliseconds(300);
    BK_LOGI(TAG, "awbtrack off gains B3=%02X B4=%02X B5=%02X\r\n",
            isptest_read(0, 0xB3), isptest_read(0, 0xB4), isptest_read(0, 0xB5));
    capture_stats_line("awbtrack off gains_1.0", out, out_len, &used);

    for (size_t i = 0; i < sizeof(manual) / sizeof(manual[0]); i++) {
        (void)camera_test_write_reg(0, 0xB3, manual[i].r);
        (void)camera_test_write_reg(0, 0xB4, manual[i].g);
        (void)camera_test_write_reg(0, 0xB5, manual[i].b);
        rtos_delay_milliseconds(350);
        BK_LOGI(TAG, "awbtrack %s readback B3=%02X B4=%02X B5=%02X\r\n",
                manual[i].label, isptest_read(0, 0xB3),
                isptest_read(0, 0xB4), isptest_read(0, 0xB5));
        capture_stats_line(manual[i].label, out, out_len, &used);
    }

    /* Reset sensor RGB gains to 1.0 and let internal AWB run again.
     * Sample B3/B4/B5 + frame stats every 500 ms to see whether AWB adapts. */
    (void)camera_test_write_reg(0, 0xB3, 0x40);
    (void)camera_test_write_reg(0, 0xB4, 0x40);
    (void)camera_test_write_reg(0, 0xB5, 0x40);
    (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 | 0x02U));
    for (int i = 0; i < 8; i++) {
        rtos_delay_milliseconds(500);
        BK_LOGI(TAG, "awbtrack auto t=%ums B3=%02X B4=%02X B5=%02X\r\n",
                (unsigned int)((i + 1) * 500),
                isptest_read(0, 0xB3), isptest_read(0, 0xB4), isptest_read(0, 0xB5));
        snprintf(label, sizeof(label), "awbtrack auto t=%ums", (unsigned int)((i + 1) * 500));
        capture_stats_line(label, out, out_len, &used);
    }

    (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 & ~0x02U));
    (void)camera_test_write_reg(0, 0xB3, save_b3);
    (void)camera_test_write_reg(0, 0xB4, save_b4);
    (void)camera_test_write_reg(0, 0xB5, save_b5);
    (void)camera_test_write_reg(0, 0xAD, save_ad);
    (void)camera_test_write_reg(0, 0xAE, save_ae);
    (void)camera_test_write_reg(0, 0xAF, save_af);
    (void)camera_test_write_reg(0, 0x82, save_82);
    (void)camera_test_write_reg(0, 0xFE, 0x00);
    rtos_delay_milliseconds(300);
    BK_LOGI(TAG, "awbtrack done, sensor AWB/gains restored\r\n");
    out_printf(out, out_len, &used, "awbtrack done; see serial log\n");
    return (int)used;
}

static void handle_awbtrack(int fd)
{
    int n = build_awbtrack(s_resp, sizeof(s_resp));
    if (n < 0) {
        http_send_text(fd, 500, "Internal Server Error", "awbtrack failed\n");
        return;
    }
    if (strncmp(s_resp, "ERR:", 4) == 0) {
        http_send_text(fd, 503, "Service Unavailable", s_resp);
        return;
    }
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8",
                             s_resp, (size_t)n);
}

typedef struct {
    uint8_t reg;
    uint8_t val;
} awbcfg_reg_t;

static void awbcfg_write_p1(const awbcfg_reg_t *regs, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        (void)camera_test_write_reg(1, regs[i].reg, regs[i].val);
    }
}

static int build_awbcfg(char *out, size_t out_len)
{
    static const uint8_t save_regs[] = {
        0x50, 0x52, 0x61, 0x62, 0x63, 0x64, 0x65,
        0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F,
        0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x7F,
        0x79, 0x7A, 0x7B, 0x7C, 0x7D, 0x7E,
    };
    static const awbcfg_reg_t v_gray63[] = {
        {0x63, 0x00},
    };
    static const awbcfg_reg_t v_pre50[] = {
        {0x50, 0x00},
    };
    static const awbcfg_reg_t v_clear64[] = {
        {0x64, 0x00},
    };
    static const awbcfg_reg_t v_indoor73[] = {
        {0x73, 0x00}, {0x70, 0x10}, {0x71, 0xE8}, {0x72, 0xC0}, {0x7F, 0x08},
    };
    static const awbcfg_reg_t v_everyn0[] = {
        {0x74, 0x00}, {0x75, 0x00},
    };
    static const awbcfg_reg_t v_esp_ctrl[] = {
        {0x52, 0x57}, {0x61, 0xD3}, {0x62, 0xB5}, {0x63, 0x00}, {0x64, 0x00},
        {0x65, 0x04}, {0x67, 0xB2}, {0x68, 0xAC}, {0x69, 0x00},
        {0x6A, 0xB2}, {0x6B, 0xAC}, {0x6C, 0xB2}, {0x6D, 0xAC},
        {0x6E, 0x40}, {0x6F, 0x18}, {0x70, 0x10}, {0x71, 0xE8},
        {0x72, 0xC0}, {0x73, 0x00}, {0x74, 0x01}, {0x75, 0x01},
        {0x7F, 0x08}, {0x79, 0x50}, {0x7A, 0x58}, {0x7B, 0x46},
    };
    static const struct {
        const char *name;
        const awbcfg_reg_t *regs;
        size_t n;
    } variants[] = {
        {"awbcfg baseline", NULL, 0},
        {"awbcfg gray63_off", v_gray63, sizeof(v_gray63) / sizeof(v_gray63[0])},
        {"awbcfg pre50_off", v_pre50, sizeof(v_pre50) / sizeof(v_pre50[0])},
        {"awbcfg clear64", v_clear64, sizeof(v_clear64) / sizeof(v_clear64[0])},
        {"awbcfg indoor73_auto", v_indoor73, sizeof(v_indoor73) / sizeof(v_indoor73[0])},
        {"awbcfg everyn0", v_everyn0, sizeof(v_everyn0) / sizeof(v_everyn0[0])},
        {"awbcfg esp_ctrl", v_esp_ctrl, sizeof(v_esp_ctrl) / sizeof(v_esp_ctrl[0])},
    };
    uint8_t saved[sizeof(save_regs)];
    uint8_t save_82 = 0xFA;
    uint8_t save_ad = 0x80;
    uint8_t save_ae = 0x80;
    uint8_t save_af = 0x80;
    uint8_t save_b3 = 0x40;
    uint8_t save_b4 = 0x40;
    uint8_t save_b5 = 0x40;
    char label[64];
    size_t used = 0;
    int n;

    if (out == NULL || out_len == 0) {
        return -1;
    }
    if (!camera_test_is_ready()) {
        n = snprintf(out, out_len, "ERR: camera not ready\n");
        return n;
    }
    out[0] = '\0';

    (void)camera_test_read_reg(0, 0x82, &save_82);
    (void)camera_test_read_reg(0, 0xAD, &save_ad);
    (void)camera_test_read_reg(0, 0xAE, &save_ae);
    (void)camera_test_read_reg(0, 0xAF, &save_af);
    (void)camera_test_read_reg(0, 0xB3, &save_b3);
    (void)camera_test_read_reg(0, 0xB4, &save_b4);
    (void)camera_test_read_reg(0, 0xB5, &save_b5);
    for (size_t i = 0; i < sizeof(save_regs); i++) {
        saved[i] = isptest_read(1, save_regs[i]);
    }

    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
        /* Restore baseline AWB parameter block. */
        for (size_t i = 0; i < sizeof(save_regs); i++) {
            (void)camera_test_write_reg(1, save_regs[i], saved[i]);
        }
        if (variants[v].regs != NULL) {
            awbcfg_write_p1(variants[v].regs, variants[v].n);
        }
        (void)camera_test_write_reg(0, 0xAD, 0x80);
        (void)camera_test_write_reg(0, 0xAE, 0x80);
        (void)camera_test_write_reg(0, 0xAF, 0x80);
        /* AWB off, reset gains to 1.0, then enable AWB again. */
        (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 & ~0x02U));
        (void)camera_test_write_reg(0, 0xB3, 0x40);
        (void)camera_test_write_reg(0, 0xB4, 0x40);
        (void)camera_test_write_reg(0, 0xB5, 0x40);
        rtos_delay_milliseconds(100);
        (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 | 0x02U));
        for (int t = 1; t <= 3; t++) {
            rtos_delay_milliseconds(500);
            BK_LOGI(TAG, "%s t=%dms B3=%02X B4=%02X B5=%02X\r\n",
                    variants[v].name, t * 500,
                    isptest_read(0, 0xB3), isptest_read(0, 0xB4), isptest_read(0, 0xB5));
        }
        snprintf(label, sizeof(label), "%s stats", variants[v].name);
        capture_stats_line(label, out, out_len, &used);
    }

    for (size_t i = 0; i < sizeof(save_regs); i++) {
        (void)camera_test_write_reg(1, save_regs[i], saved[i]);
    }
    (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 & ~0x02U));
    (void)camera_test_write_reg(0, 0xB3, save_b3);
    (void)camera_test_write_reg(0, 0xB4, save_b4);
    (void)camera_test_write_reg(0, 0xB5, save_b5);
    (void)camera_test_write_reg(0, 0xAD, save_ad);
    (void)camera_test_write_reg(0, 0xAE, save_ae);
    (void)camera_test_write_reg(0, 0xAF, save_af);
    (void)camera_test_write_reg(0, 0x82, save_82);
    (void)camera_test_write_reg(0, 0xFE, 0x00);
    rtos_delay_milliseconds(300);
    BK_LOGI(TAG, "awbcfg done, sensor AWB config restored\r\n");
    out_printf(out, out_len, &used, "awbcfg done; see serial log\n");
    return (int)used;
}

static void handle_awbcfg(int fd)
{
    int n = build_awbcfg(s_resp, sizeof(s_resp));
    if (n < 0) {
        http_send_text(fd, 500, "Internal Server Error", "awbcfg failed\n");
        return;
    }
    if (strncmp(s_resp, "ERR:", 4) == 0) {
        http_send_text(fd, 503, "Service Unavailable", s_resp);
        return;
    }
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8",
                             s_resp, (size_t)n);
}

static int build_awbwin(char *out, size_t out_len)
{
    static const struct {
        const char *name;
        uint8_t x0;
        uint8_t y0;
        uint8_t x1;
        uint8_t y1;
    } wins[] = {
        {"awbwin default", 0x06, 0x04, 0x60, 0x90},
        {"awbwin full_sensor8", 0x14, 0x0F, 0xB6, 0x89},
        {"awbwin crop_rel8", 0x02, 0x02, 0x9F, 0x77},
        {"awbwin mixed16_8", 0x0A, 0x0F, 0x5B, 0x89},
        {"awbwin out8", 0x02, 0x02, 0x4E, 0x3A},
        {"awbwin full_ff", 0x00, 0x00, 0xFF, 0xFF},
    };
    uint8_t save_ec = 0x06;
    uint8_t save_ed = 0x04;
    uint8_t save_ee = 0x60;
    uint8_t save_ef = 0x90;
    uint8_t save_82 = 0xFA;
    uint8_t save_ad = 0x80;
    uint8_t save_ae = 0x80;
    uint8_t save_af = 0x80;
    uint8_t save_b3 = 0x40;
    uint8_t save_b4 = 0x40;
    uint8_t save_b5 = 0x40;
    char label[64];
    size_t used = 0;
    int n;

    if (out == NULL || out_len == 0) {
        return -1;
    }
    if (!camera_test_is_ready()) {
        n = snprintf(out, out_len, "ERR: camera not ready\n");
        return n;
    }
    out[0] = '\0';

    (void)camera_test_read_reg(0, 0xEC, &save_ec);
    (void)camera_test_read_reg(0, 0xED, &save_ed);
    (void)camera_test_read_reg(0, 0xEE, &save_ee);
    (void)camera_test_read_reg(0, 0xEF, &save_ef);
    (void)camera_test_read_reg(0, 0x82, &save_82);
    (void)camera_test_read_reg(0, 0xAD, &save_ad);
    (void)camera_test_read_reg(0, 0xAE, &save_ae);
    (void)camera_test_read_reg(0, 0xAF, &save_af);
    (void)camera_test_read_reg(0, 0xB3, &save_b3);
    (void)camera_test_read_reg(0, 0xB4, &save_b4);
    (void)camera_test_read_reg(0, 0xB5, &save_b5);

    for (size_t i = 0; i < sizeof(wins) / sizeof(wins[0]); i++) {
        (void)camera_test_write_reg(0, 0xEC, wins[i].x0);
        (void)camera_test_write_reg(0, 0xED, wins[i].y0);
        (void)camera_test_write_reg(0, 0xEE, wins[i].x1);
        (void)camera_test_write_reg(0, 0xEF, wins[i].y1);
        (void)camera_test_write_reg(0, 0xAD, 0x80);
        (void)camera_test_write_reg(0, 0xAE, 0x80);
        (void)camera_test_write_reg(0, 0xAF, 0x80);
        /* Restart AWB from reset gains so the new window takes effect. */
        (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 & ~0x02U));
        (void)camera_test_write_reg(0, 0xB3, 0x40);
        (void)camera_test_write_reg(0, 0xB4, 0x40);
        (void)camera_test_write_reg(0, 0xB5, 0x40);
        rtos_delay_milliseconds(100);
        (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 | 0x02U));
        for (int t = 1; t <= 3; t++) {
            rtos_delay_milliseconds(500);
            BK_LOGI(TAG, "%s t=%dms B3=%02X B4=%02X B5=%02X\r\n",
                    wins[i].name, t * 500,
                    isptest_read(0, 0xB3), isptest_read(0, 0xB4), isptest_read(0, 0xB5));
        }
        snprintf(label, sizeof(label), "%s stats", wins[i].name);
        capture_stats_line(label, out, out_len, &used);
    }

    (void)camera_test_write_reg(0, 0xEC, save_ec);
    (void)camera_test_write_reg(0, 0xED, save_ed);
    (void)camera_test_write_reg(0, 0xEE, save_ee);
    (void)camera_test_write_reg(0, 0xEF, save_ef);
    (void)camera_test_write_reg(0, 0x82, (uint8_t)(save_82 & ~0x02U));
    (void)camera_test_write_reg(0, 0xB3, save_b3);
    (void)camera_test_write_reg(0, 0xB4, save_b4);
    (void)camera_test_write_reg(0, 0xB5, save_b5);
    (void)camera_test_write_reg(0, 0xAD, save_ad);
    (void)camera_test_write_reg(0, 0xAE, save_ae);
    (void)camera_test_write_reg(0, 0xAF, save_af);
    (void)camera_test_write_reg(0, 0x82, save_82);
    (void)camera_test_write_reg(0, 0xFE, 0x00);
    rtos_delay_milliseconds(300);
    BK_LOGI(TAG, "awbwin done, sensor AWB window restored\r\n");
    out_printf(out, out_len, &used, "awbwin done; see serial log\n");
    return (int)used;
}

static void handle_awbwin(int fd)
{
    int n = build_awbwin(s_resp, sizeof(s_resp));
    if (n < 0) {
        http_send_text(fd, 500, "Internal Server Error", "awbwin failed\n");
        return;
    }
    if (strncmp(s_resp, "ERR:", 4) == 0) {
        http_send_text(fd, 503, "Service Unavailable", s_resp);
        return;
    }
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8",
                             s_resp, (size_t)n);
}

static void execute_command(char *cmd, char *out, size_t out_len)
{
    char *arg;
    size_t used = 0;

    out[0] = '\0';
    trim_inplace(cmd);
    if (cmd[0] == '\0') {
        out_printf(out, out_len, &used, "ERR: empty command\n");
        return;
    }
    arg = cmd;
    while (*arg != '\0' && *arg != ' ' && *arg != '\t') {
        arg++;
    }
    if (*arg != '\0') {
        *arg++ = '\0';
        while (*arg == ' ' || *arg == '\t') {
            arg++;
        }
    }
    trim_inplace(arg);

    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
        out_printf(out, out_len, &used,
                   "Commands:\n"
                   "  help                 show this help\n"
                   "  status               camera / SD / WiFi status\n"
                   "  ls                   list files on the SD card (1:/)\n"
                   "  capture [name]       capture 640x480 BMP to SD (default CAP_0001.BMP)\n"
                   "  layout [name]        show/set YUV layout (auto/yuyv/yvyu/uyvy/vyuy/yyuv/uvyy)\n"
                   "  yuvstats             capture frame and print YUV byte statistics (also serial log)\n"
                   "  diag                 dump YUV stats + key GC2145 registers to serial log\n"
                   "  hwtest               run GC2145 white/red/green/magenta test patterns and log stats\n"
                   "  wbtest               compare AWB auto vs manual R/G/B ratios and log stats\n"
                   "  awbtrack             sweep B3/B4/B5 gains + sample internal AWB adaptation\n"
                   "  awbcfg               test candidate AWB parameter variants\n"
                   "  awbwin               test AWB measure-window coordinate variants\n"
                   "  isptest              toggle CC/LSC/AWB, test AWB window + 3 test-pattern tap points\n"
                   "  camreg <p> <r> [v]   read/write GC2145 register (page/reg/value)\n"
                   "  reboot               reboot the board\n");
    } else if (strcmp(cmd, "status") == 0 || strcmp(cmd, "info") == 0) {
        uint32_t total = 0;
        uint32_t free_mb = 0;
        uint32_t cluster = 0;
        sdcard_test_get_usage(&total, &free_mb, &cluster);
        out_printf(out, out_len, &used, "camera: %s, frames=%u, fps=%u\n",
                   camera_test_is_ready() ? "ready" : "not ready",
                   (unsigned int)camera_test_get_frame_count(),
                   (unsigned int)camera_test_get_fps());
        out_printf(out, out_len, &used, "sd: %s, total=%u MB, free=%u MB, cluster=%u KB\n",
                   sdcard_test_is_mounted() ? "mounted" : "not mounted",
                   (unsigned int)total, (unsigned int)free_mb, (unsigned int)cluster);
        out_printf(out, out_len, &used, "ap: ssid=%s, ip=%s, url=http://%s/\n",
                   s_ssid, s_ip, s_ip);
        out_printf(out, out_len, &used, "uptime=%u ms\n",
                   (unsigned int)rtos_get_time());
    } else if (strcmp(cmd, "ls") == 0 || strcmp(cmd, "list") == 0 || strcmp(cmd, "files") == 0) {
        uint32_t n = sdcard_test_list_text(out, (uint32_t)out_len);
        if (n == 0) {
            out_printf(out, out_len, &used, "(empty)\n");
        }
    } else if (strcmp(cmd, "capture") == 0 || strcmp(cmd, "cap") == 0 || strcmp(cmd, "photo") == 0) {
        char name[48];
        uint32_t size = 0;
        if (arg[0] != '\0') {
            if (strlen(arg) >= sizeof(name)) {
                out_printf(out, out_len, &used, "ERR: filename too long (max 40)\n");
                return;
            }
            strcpy(name, arg);
        } else {
            snprintf(name, sizeof(name), "CAP_%04u.BMP", (unsigned int)(++s_capture_seq));
        }
        if (sdcard_test_capture_bmp(name, &size) == BK_OK) {
            out_printf(out, out_len, &used, "OK: saved 1:/%s (%u bytes, 640x480 BMP)\n",
                       name, (unsigned int)size);
        } else {
            out_printf(out, out_len, &used, "ERR: capture failed (camera/SD/filename)\n");
        }
    } else if (strcmp(cmd, "layout") == 0) {
        if (arg[0] == '\0') {
            out_printf(out, out_len, &used,
                       "layout: active=%s auto=%s override=%s\n"
                       "usage: layout auto|yuyv|yvyu|uyvy|vyuy|yyuv|uvyy\n",
                       yuv_layout_name(yuv_layout_active()),
                       yuv_layout_name(yuv_layout_auto_detected()),
                       yuv_layout_name(yuv_layout_override()));
        } else {
            yuv_layout_t l = YUV_LAYOUT_AUTO;
            if (!yuv_layout_parse(arg, &l)) {
                out_printf(out, out_len, &used, "ERR: unknown layout '%s'\n", arg);
            } else {
                yuv_layout_set_override(l);
                out_printf(out, out_len, &used, "OK: layout active=%s auto=%s override=%s\n",
                           yuv_layout_name(yuv_layout_active()),
                           yuv_layout_name(yuv_layout_auto_detected()),
                           yuv_layout_name(yuv_layout_override()));
            }
        }
    } else if (strcmp(cmd, "yuvstats") == 0 || strcmp(cmd, "stats") == 0) {
        int n = build_yuvstats(out, out_len);
        if (n > 0) {
            used = (size_t)n;
        }
    } else if (strcmp(cmd, "diag") == 0 || strcmp(cmd, "camdump") == 0) {
        int n = build_diag(out, out_len);
        if (n > 0) {
            used = (size_t)n;
        }
    } else if (strcmp(cmd, "hwtest") == 0) {
        int n = build_hwtest(out, out_len);
        if (n > 0) {
            used = (size_t)n;
        }
    } else if (strcmp(cmd, "wbtest") == 0) {
        int n = build_wbtest(out, out_len);
        if (n > 0) {
            used = (size_t)n;
        }
    } else if (strcmp(cmd, "awbtrack") == 0) {
        int n = build_awbtrack(out, out_len);
        if (n > 0) {
            used = (size_t)n;
        }
    } else if (strcmp(cmd, "awbcfg") == 0) {
        int n = build_awbcfg(out, out_len);
        if (n > 0) {
            used = (size_t)n;
        }
    } else if (strcmp(cmd, "awbwin") == 0) {
        int n = build_awbwin(out, out_len);
        if (n > 0) {
            used = (size_t)n;
        }
    } else if (strcmp(cmd, "isptest") == 0 || strcmp(cmd, "isp") == 0) {
        int n = build_isptest(out, out_len);
        if (n > 0) {
            used = (size_t)n;
        }
    } else if (strcmp(cmd, "camreg") == 0 || strcmp(cmd, "reg") == 0) {
        unsigned int page = 0;
        unsigned int reg = 0;
        unsigned int val = 0;
        int cnt = sscanf(arg, "%i %i %i", &page, &reg, &val);
        uint8_t rv = 0;
        if (cnt == 2) {
            if (camera_test_read_reg((uint8_t)page, (uint8_t)reg, &rv) == BK_OK) {
                out_printf(out, out_len, &used,
                           "OK: page=%u reg=0x%02X val=0x%02X (%u)\n",
                           page, reg & 0xFF, rv, rv);
            } else {
                out_printf(out, out_len, &used, "ERR: read failed\n");
            }
        } else if (cnt == 3) {
            bk_err_t ret = camera_test_write_reg((uint8_t)page, (uint8_t)reg, (uint8_t)val);
            if (ret == BK_OK && camera_test_read_reg((uint8_t)page, (uint8_t)reg, &rv) == BK_OK) {
                out_printf(out, out_len, &used,
                           "OK: wrote page=%u reg=0x%02X val=0x%02X, readback=0x%02X\n",
                           page, reg & 0xFF, val & 0xFF, rv);
            } else {
                out_printf(out, out_len, &used, "ERR: write failed (%d)\n", ret);
            }
        } else {
            out_printf(out, out_len, &used, "usage: camreg <page> <reg> [value]\n");
        }
    } else if (strcmp(cmd, "reboot") == 0 || strcmp(cmd, "reset") == 0) {
        s_reboot_pending = true;
        out_printf(out, out_len, &used, "Rebooting board...\n");
    } else {
        out_printf(out, out_len, &used, "ERR: unknown command '%s'\nType 'help' for commands.\n", cmd);
    }
}

static bool extract_command(const char *query, const char *body, char *out, size_t out_len)
{
    if (query_get_param(query, "cmd", out, out_len, true)) {
        trim_inplace(out);
        return out[0] != '\0';
    }
    if (body != NULL && body[0] != '\0') {
        char raw[512];
        size_t n = strlen(body);
        if (n >= sizeof(raw)) {
            n = sizeof(raw) - 1;
        }
        memcpy(raw, body, n);
        raw[n] = '\0';
        trim_inplace(raw);
        if (strncmp(raw, "cmd=", 4) == 0) {
            url_decode_n(raw + 4, strlen(raw + 4), out, out_len);
        } else {
            url_decode_n(raw, strlen(raw), out, out_len);
        }
        trim_inplace(out);
        return out[0] != '\0';
    }
    if (query != NULL && query[0] != '\0' && strchr(query, '=') == NULL) {
        url_decode_n(query, strlen(query), out, out_len);
        trim_inplace(out);
        return out[0] != '\0';
    }
    return false;
}

static void handle_cmd(int fd, const char *query, const char *body)
{
    char cmd[512];

    if (!extract_command(query, body, cmd, sizeof(cmd))) {
        http_send_text(fd, 400, "Bad Request", "missing command\n");
        return;
    }
    BK_LOGI(TAG, "cmd: %s\r\n", cmd);
    execute_command(cmd, s_resp, sizeof(s_resp));
    BK_LOGI(TAG, "cmd out: %s\r\n", s_resp);
    (void)http_send_response(fd, 200, "OK", "text/plain; charset=utf-8",
                             s_resp, strlen(s_resp));
}

static void handle_client(int fd)
{
    size_t len = 0;
    char *hdr_end = NULL;
    uint32_t start = rtos_get_time();
    size_t hdr_len;
    size_t content_len;
    size_t have;
    char *body;
    char method[8];
    char target[256];
    char *query = NULL;
    char *qmark;
    const char *path;

    s_req[0] = '\0';
    while (len < sizeof(s_req) - 1) {
        int n = recv(fd, s_req + len, sizeof(s_req) - 1 - len, 0);
        if (n > 0) {
            len += (size_t)n;
            s_req[len] = '\0';
            hdr_end = strstr(s_req, "\r\n\r\n");
            if (hdr_end != NULL) {
                break;
            }
            if ((rtos_get_time() - start) > 3000U) {
                break;
            }
        } else if (n == 0) {
            break;
        } else {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
    }
    if (hdr_end == NULL) {
        if (len > 0) {
            http_send_text(fd, 400, "Bad Request", "incomplete HTTP request\n");
        }
        return;
    }

    hdr_len = (size_t)(hdr_end - s_req) + 4U;
    content_len = find_content_length(s_req, hdr_end);
    if (content_len > 1024U) {
        http_send_text(fd, 413, "Payload Too Large", "request body too large\n");
        return;
    }
    have = len - hdr_len;
    while (have < content_len && len < sizeof(s_req) - 1) {
        int n = recv(fd, s_req + len, sizeof(s_req) - 1 - len, 0);
        if (n > 0) {
            len += (size_t)n;
            have += (size_t)n;
            s_req[len] = '\0';
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    body = NULL;
    if (have >= content_len) {
        body = s_req + hdr_len;
        body[content_len] = '\0';
    }

    if (sscanf(s_req, "%7s %255s", method, target) != 2) {
        http_send_text(fd, 400, "Bad Request", "bad request line\n");
        return;
    }
    qmark = strchr(target, '?');
    if (qmark != NULL) {
        *qmark = '\0';
        query = qmark + 1;
    }
    path = target;

    if (strcmp(method, "GET") == 0 &&
        (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)) {
        (void)http_send_response(fd, 200, "OK", "text/html; charset=utf-8",
                                 CONTROL_PANEL_HTML, sizeof(CONTROL_PANEL_HTML) - 1);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/favicon.ico") == 0) {
        (void)http_send_response(fd, 204, "No Content", "image/x-icon", NULL, 0);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
        handle_status(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/snapshot.bmp") == 0) {
        handle_snapshot(fd, query);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/yuvstats") == 0) {
        handle_yuvstats(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/diag") == 0) {
        handle_diag(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/hwtest") == 0) {
        handle_hwtest(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/wbtest") == 0) {
        handle_wbtest(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/isptest") == 0) {
        handle_isptest(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/awbtrack") == 0) {
        handle_awbtrack(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/awbcfg") == 0) {
        handle_awbcfg(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/awbwin") == 0) {
        handle_awbwin(fd);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/files") == 0) {
        handle_files(fd);
    } else if ((strcmp(method, "GET") == 0 || strcmp(method, "POST") == 0) &&
               strcmp(path, "/api/cmd") == 0) {
        handle_cmd(fd, query, body);
    } else {
        http_send_text(fd, 404, "Not Found", "not found\n");
    }
}

static int http_listen_socket(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int on = 1;
    struct sockaddr_in addr;

    if (fd < 0) {
        BK_LOGE(TAG, "socket failed: %d\r\n", errno);
        return -1;
    }
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(CP_HTTP_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        BK_LOGE(TAG, "bind :%d failed: %d\r\n", CP_HTTP_PORT, errno);
        close(fd);
        return -1;
    }
    if (listen(fd, 3) < 0) {
        BK_LOGE(TAG, "listen failed: %d\r\n", errno);
        close(fd);
        return -1;
    }
    return fd;
}

static void http_server_task(beken_thread_arg_t arg)
{
    int listen_fd;

    (void)arg;
    listen_fd = http_listen_socket();
    if (listen_fd < 0) {
        rtos_delete_thread(NULL);
        return;
    }
    BK_LOGI(TAG, "HTTP server listening on port %d\r\n", CP_HTTP_PORT);

    while (1) {
        fd_set rfds;
        struct timeval tv;
        struct sockaddr_in client;
        socklen_t clen = sizeof(client);
        int sel;
        int fd;

        FD_ZERO(&rfds);
        FD_SET(listen_fd, &rfds);
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        sel = select(listen_fd + 1, &rfds, NULL, NULL, &tv);
        if (sel <= 0) {
            if (sel < 0) {
                rtos_delay_milliseconds(50);
            }
            continue;
        }
        fd = accept(listen_fd, (struct sockaddr *)&client, &clen);
        if (fd < 0) {
            rtos_delay_milliseconds(10);
            continue;
        }
        {
            struct timeval rto;
            rto.tv_sec = 2;
            rto.tv_usec = 0;
            (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rto, sizeof(rto));
            rto.tv_sec = 5;
            rto.tv_usec = 0;
            (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &rto, sizeof(rto));
        }
        handle_client(fd);
        close(fd);

        if (s_reboot_pending) {
            s_reboot_pending = false;
            BK_LOGI(TAG, "reboot requested via control panel\r\n");
            rtos_delay_milliseconds(300);
            bk_reboot();
        }
    }
}

bk_err_t control_panel_start(void)
{
    wifi_ap_config_t ap_cfg = WIFI_DEFAULT_AP_CONFIG();
    netif_ip4_config_t ip_cfg;
    netif_ip4_config_t actual;
    uint8_t mac[6] = {0};
    beken_thread_t thread = NULL;
    bk_err_t ret;

    if (s_started) {
        return BK_OK;
    }

    memset(&ip_cfg, 0, sizeof(ip_cfg));
    snprintf(ip_cfg.ip, sizeof(ip_cfg.ip), "%s", CP_AP_IP);
    snprintf(ip_cfg.mask, sizeof(ip_cfg.mask), "%s", CP_AP_MASK);
    snprintf(ip_cfg.gateway, sizeof(ip_cfg.gateway), "%s", CP_AP_GW);
    snprintf(ip_cfg.dns, sizeof(ip_cfg.dns), "%s", CP_AP_GW);
    ret = bk_netif_set_ip4_config(NETIF_IF_AP, &ip_cfg);
    BK_LOGI(TAG, "ap ip config ret=%d\r\n", ret);
    if (ret != BK_OK) {
        return ret;
    }

    if (bk_wifi_ap_get_mac(mac) == BK_OK) {
        snprintf(s_ssid, sizeof(s_ssid), CP_AP_SSID_PREFIX "-%02X%02X", mac[4], mac[5]);
    } else {
        snprintf(s_ssid, sizeof(s_ssid), CP_AP_SSID_PREFIX "-MUSEUM");
    }
    snprintf(ap_cfg.ssid, sizeof(ap_cfg.ssid), "%s", s_ssid);
    snprintf(ap_cfg.password, sizeof(ap_cfg.password), "%s", CP_AP_PASSWORD);
    ap_cfg.channel = CP_AP_CHANNEL;
    ap_cfg.security = WIFI_SECURITY_WPA2_AES;
    ap_cfg.max_con = 2;
    ap_cfg.hidden = 0;
    ap_cfg.acs = 0;
    ap_cfg.disable_dns_server = 0;

    ret = bk_wifi_ap_set_config(&ap_cfg);
    BK_LOGI(TAG, "ap set_config ret=%d\r\n", ret);
    if (ret != BK_OK) {
        return ret;
    }
    ret = bk_wifi_ap_start();
    BK_LOGI(TAG, "ap start ret=%d\r\n", ret);
    if (ret != BK_OK) {
        return ret;
    }

    snprintf(s_ip, sizeof(s_ip), "%s", CP_AP_IP);
    memset(&actual, 0, sizeof(actual));
    if (bk_netif_get_ip4_config(NETIF_IF_AP, &actual) == BK_OK &&
        actual.ip[0] != '\0' && strcmp(actual.ip, "0.0.0.0") != 0) {
        snprintf(s_ip, sizeof(s_ip), "%s", actual.ip);
        BK_LOGI(TAG, "AP netif ip=%s mask=%s gw=%s\r\n", actual.ip, actual.mask, actual.gateway);
    }
    s_started = true;
    BK_LOGI(TAG, "SoftAP ssid=\"%s\" password=\"%s\" url=http://%s/\r\n",
            s_ssid, CP_AP_PASSWORD, s_ip);

    ret = rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "tars_http",
                             (beken_thread_function_t)http_server_task, 6144, NULL);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "http thread create failed: %d\r\n", ret);
        s_started = false;
        return ret;
    }
    return BK_OK;
}

const char *control_panel_get_ssid(void)
{
    return s_ssid;
}

const char *control_panel_get_ip(void)
{
    return s_ip;
}

bool control_panel_is_started(void)
{
    return s_started;
}
