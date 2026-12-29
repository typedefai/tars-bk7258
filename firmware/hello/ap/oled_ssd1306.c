#include "oled_ssd1306.h"
#include "font5x7.h"

#include <string.h>
#include <components/log.h>
#include <driver/i2c.h>
#include <os/os.h>

#define TAG "OLED"

#define OLED_I2C_ID          I2C_ID_1
#define OLED_I2C_BAUD_RATE   I2C_BAUD_RATE_400KHZ
#define OLED_I2C_TIMEOUT_MS  100
#define OLED_ADDR_PRIMARY    0x3C
#define OLED_ADDR_ALT        0x3D
#define OLED_PAGE_COUNT      (OLED_HEIGHT / 8)

static uint8_t s_framebuffer[OLED_PAGE_COUNT][OLED_WIDTH];
static uint8_t s_i2c_addr;
static bool s_ready;

static bk_err_t oled_write_cmds(const uint8_t *cmds, uint32_t len)
{
    uint8_t buf[32];

    while (len > 0) {
        uint32_t chunk = (len > (sizeof(buf) - 1)) ? (sizeof(buf) - 1) : len;
        buf[0] = 0x00; /* Co = 0, D/C# = 0: command stream */
        memcpy(&buf[1], cmds, chunk);

        bk_err_t ret = bk_i2c_master_write(OLED_I2C_ID, s_i2c_addr, buf,
                                           chunk + 1, OLED_I2C_TIMEOUT_MS);
        if (ret != BK_OK) {
            return ret;
        }

        cmds += chunk;
        len -= chunk;
    }

    return BK_OK;
}

static bk_err_t oled_write_data(const uint8_t *data, uint32_t len)
{
    uint8_t buf[33];

    while (len > 0) {
        uint32_t chunk = (len > (sizeof(buf) - 1)) ? (sizeof(buf) - 1) : len;
        buf[0] = 0x40; /* Co = 0, D/C# = 1: data stream */
        memcpy(&buf[1], data, chunk);

        bk_err_t ret = bk_i2c_master_write(OLED_I2C_ID, s_i2c_addr, buf,
                                           chunk + 1, OLED_I2C_TIMEOUT_MS);
        if (ret != BK_OK) {
            return ret;
        }

        data += chunk;
        len -= chunk;
    }

    return BK_OK;
}

static bool oled_probe(uint8_t addr)
{
    uint8_t cmd[] = {0x00, 0xAE}; /* display off, harmless for probing */
    return bk_i2c_master_write(OLED_I2C_ID, addr, cmd, sizeof(cmd), 50) == BK_OK;
}

static void oled_set_pixel(uint8_t x, uint8_t y)
{
    if (x >= OLED_WIDTH || y >= OLED_HEIGHT) {
        return;
    }
    s_framebuffer[y / 8][x] |= (uint8_t)(1U << (y % 8));
}

static void oled_draw_char(uint8_t x, uint8_t y, char ch, uint8_t scale)
{
    if (ch < 0x20 || ch > 0x7E) {
        ch = '?';
    }
    if (scale == 0) {
        scale = 1;
    }

    const uint8_t *glyph = font5x7[ch - 0x20];
    for (uint8_t col = 0; col < 5; col++) {
        uint8_t column = glyph[col];
        for (uint8_t row = 0; row < 8; row++) {
            if ((column & (1U << row)) == 0) {
                continue;
            }
            for (uint8_t sy = 0; sy < scale; sy++) {
                for (uint8_t sx = 0; sx < scale; sx++) {
                    oled_set_pixel((uint8_t)(x + col * scale + sx),
                                   (uint8_t)(y + row * scale + sy));
                }
            }
        }
    }
}

bk_err_t oled_init(void)
{
    static const uint8_t init_seq[] = {
        0xAE,       /* display off */
        0xD5, 0x80, /* clock divide / oscillator frequency */
        0xA8, 0x3F, /* multiplex ratio: 64 rows */
        0xD3, 0x00, /* display offset: 0 */
        0x40,       /* display start line: 0 */
        0x8D, 0x14, /* charge pump enable */
        0x20, 0x02, /* page addressing mode */
        0xA1,       /* segment remap */
        0xC8,       /* COM scan direction: remapped */
        0xDA, 0x12, /* COM pins hardware config */
        0x81, 0xCF, /* contrast */
        0xD9, 0xF1, /* pre-charge period */
        0xDB, 0x40, /* VCOMH deselect level */
        0xA4,       /* resume display from RAM */
        0xA6,       /* normal display */
        0x2E,       /* deactivate scroll */
        0xAF,       /* display on */
    };

    bk_err_t ret = bk_i2c_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2c driver init failed: %d\r\n", ret);
        return ret;
    }

    i2c_config_t cfg = {
        .baud_rate = OLED_I2C_BAUD_RATE,
        .addr_mode = I2C_ADDR_MODE_7BIT,
        .slave_addr = OLED_ADDR_PRIMARY,
    };

    ret = bk_i2c_init(OLED_I2C_ID, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2c1 init failed: %d\r\n", ret);
        return ret;
    }

    rtos_delay_milliseconds(50);

    if (oled_probe(OLED_ADDR_PRIMARY)) {
        s_i2c_addr = OLED_ADDR_PRIMARY;
    } else if (oled_probe(OLED_ADDR_ALT)) {
        s_i2c_addr = OLED_ADDR_ALT;
    } else {
        BK_LOGE(TAG, "SSD1306 not found at 0x%02X or 0x%02X\r\n",
                OLED_ADDR_PRIMARY, OLED_ADDR_ALT);
        return BK_ERR_I2C_ACK_TIMEOUT;
    }

    ret = oled_write_cmds(init_seq, sizeof(init_seq));
    if (ret != BK_OK) {
        BK_LOGE(TAG, "SSD1306 init sequence failed: %d\r\n", ret);
        return ret;
    }

    oled_clear();
    ret = oled_flush();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "SSD1306 clear failed: %d\r\n", ret);
        return ret;
    }

    s_ready = true;
    BK_LOGI(TAG, "SSD1306 ready on I2C1 (P0=SCL, P1=SDA), addr=0x%02X\r\n",
            s_i2c_addr);
    return BK_OK;
}

void oled_clear(void)
{
    memset(s_framebuffer, 0, sizeof(s_framebuffer));
}

void oled_draw_string(uint8_t x, uint8_t y, const char *text, uint8_t scale)
{
    if (text == NULL) {
        return;
    }
    if (scale == 0) {
        scale = 1;
    }

    uint16_t cursor_x = x;
    while (*text != '\0') {
        if (cursor_x >= OLED_WIDTH) {
            break;
        }
        oled_draw_char((uint8_t)cursor_x, y, *text, scale);
        cursor_x += (uint16_t)(6 * scale);
        text++;
    }
}

bk_err_t oled_flush(void)
{
    if (s_i2c_addr == 0) {
        return BK_ERR_I2C_ACK_TIMEOUT;
    }

    for (uint8_t page = 0; page < OLED_PAGE_COUNT; page++) {
        uint8_t cmds[] = {
            0x00,
            (uint8_t)(0xB0 | page), /* set page address */
            0x00,                   /* set lower column address */
            0x10,                   /* set higher column address */
        };

        bk_err_t ret = bk_i2c_master_write(OLED_I2C_ID, s_i2c_addr, cmds,
                                           sizeof(cmds), OLED_I2C_TIMEOUT_MS);
        if (ret != BK_OK) {
            return ret;
        }

        ret = oled_write_data(&s_framebuffer[page][0], OLED_WIDTH);
        if (ret != BK_OK) {
            return ret;
        }
    }

    return BK_OK;
}

uint8_t oled_get_addr(void)
{
    return s_i2c_addr;
}

bool oled_is_ready(void)
{
    return s_ready;
}
