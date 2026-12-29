/*
 * Display driver for ESP32-S3-DualEye-LCD-1.28 (two GC9A01 240x240 round LCDs
 * sharing one SPI bus).
 *
 * The renderer produces native little-endian RGB565 pixels. GC9A01 wants
 * big-endian RGB565 on the wire, so every band is byte-swapped into a small
 * DMA buffer before it is pushed over SPI.
 */

#include "eye_display.h"
#include "eye_core.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "driver/gpio.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_dev.h"
#include "esp_lcd_gc9a01.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG = "eye_display";

/* Board wiring from the Waveshare schematic / official demo. */
#define PIN_SCLK        41
#define PIN_MOSI        42
#define PIN_MISO        40
#define PIN_LCD1_CS     47
#define PIN_LCD1_DC     45
#define PIN_LCD1_RST    48
#define PIN_LCD1_BL     46
#define PIN_LCD2_CS     38
#define PIN_LCD2_RST     8
#define PIN_LCD2_BL     39

#define LCD_PIXEL_CLOCK_HZ  (80 * 1000 * 1000)

#define LCD_GAP_X 0
#define LCD_GAP_Y 0

static SemaphoreHandle_t s_left_done;
static SemaphoreHandle_t s_right_done;

static void init_backlight(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t ch1 = {
        .gpio_num = PIN_LCD1_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .intr_type = LEDC_INTR_DISABLE,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch1));

    ledc_channel_config_t ch2 = {
        .gpio_num = PIN_LCD2_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_1,
        .timer_sel = LEDC_TIMER_0,
        .intr_type = LEDC_INTR_DISABLE,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch2));
}

void eye_display_backlight(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    uint32_t duty = (uint32_t)((1023 * percent) / 100);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
}

static bool color_done_cb(esp_lcd_panel_io_handle_t panel_io,
                          esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    BaseType_t woken = pdFALSE;
    SemaphoreHandle_t sem = (SemaphoreHandle_t)user_ctx;
    xSemaphoreGiveFromISR(sem, &woken);
    return woken == pdTRUE;
}

static esp_err_t create_panel(int cs, int rst, int x_mirror, int y_mirror, bool swap_xy,
                              SemaphoreHandle_t done_sem, esp_lcd_panel_handle_t *out_panel)
{
    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = cs,
        .dc_gpio_num = PIN_LCD1_DC,
        .pclk_hz = LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 4,
        .on_color_trans_done = color_done_cb,
        .user_ctx = done_sem,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));

    esp_lcd_panel_dev_config_t dev_cfg = {
        .reset_gpio_num = rst,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    esp_lcd_panel_handle_t panel = NULL;
    ESP_ERROR_CHECK(esp_lcd_new_panel_gc9a01(io, &dev_cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    /* The two round modules are mounted rotated relative to each other, so the
       mirroring differs per panel (matches the official Waveshare demo). */
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, x_mirror, y_mirror));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, swap_xy));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
    *out_panel = panel;
    return ESP_OK;
}

esp_err_t eye_display_init(EyePanel *left, EyePanel *right)
{
    spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCLK,
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = PIN_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = EYE_BAND_ROWS * EYE_W * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    s_left_done = xSemaphoreCreateCounting(8, 0);
    s_right_done = xSemaphoreCreateCounting(8, 0);
    if (!s_left_done || !s_right_done) return ESP_ERR_NO_MEM;

    ESP_ERROR_CHECK(create_panel(PIN_LCD1_CS, PIN_LCD1_RST, 0, 0, 1,
                                 s_left_done, &left->panel));
    ESP_ERROR_CHECK(create_panel(PIN_LCD2_CS, PIN_LCD2_RST, 1, 1, 1,
                                 s_right_done, &right->panel));

    left->done_sem = s_left_done;
    right->done_sem = s_right_done;
    left->x_gap = 0; left->y_gap = 0;
    right->x_gap = 0; right->y_gap = 0;

    /* Ping-pong band buffers in internal DMA-capable RAM. Rendering into
       external PSRAM was ~30x slower, so bands are rendered here and pushed
       immediately. */
    size_t band_bytes = EYE_BAND_ROWS * EYE_W * sizeof(uint16_t);
    for (int i = 0; i < 2; i++) {
        left->buf[i] = heap_caps_malloc(band_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        right->buf[i] = heap_caps_malloc(band_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!left->buf[i] || !right->buf[i]) {
            ESP_LOGE(TAG, "band buffer alloc failed");
            return ESP_ERR_NO_MEM;
        }
    }
    left->buf_idx = 0; left->busy_n = 0;
    right->buf_idx = 0; right->busy_n = 0;

    init_backlight();
    eye_display_backlight(70);
    ESP_LOGI(TAG, "dual GC9A01 panels ready");
    return ESP_OK;
}

/* Wait until every queued band of this panel has left the SPI bus. */
void eye_panel_wait(EyePanel *p)
{
    while (p->busy_n > 0) {
        if (xSemaphoreTake(p->done_sem, pdMS_TO_TICKS(500)) != pdTRUE) {
            ESP_LOGW(TAG, "band transfer timeout");
            p->busy_n = 0;
            return;
        }
        for (int i = 1; i < p->busy_n; i++) p->busy_q[i - 1] = p->busy_q[i];
        p->busy_n--;
    }
}

/* Give the caller the buffer to render the next band into, waiting only when
 * that particular buffer is still being transferred. */
uint16_t *eye_panel_band_buf(EyePanel *p, int *y0, int *y1, int band_rows)
{
    while (p->busy_n > 0 && p->busy_q[0] == p->buf_idx) {
        if (xSemaphoreTake(p->done_sem, pdMS_TO_TICKS(500)) != pdTRUE) {
            ESP_LOGW(TAG, "band transfer timeout");
            p->busy_n = 0;
            break;
        }
        for (int i = 1; i < p->busy_n; i++) p->busy_q[i - 1] = p->busy_q[i];
        p->busy_n--;
    }
    *y0 = 0;
    *y1 = band_rows;
    return p->buf[p->buf_idx];
}

/* Byte-swap the rendered band and start an asynchronous DMA transfer. */
esp_err_t eye_panel_band_start(EyePanel *p, int y0, int y1)
{
    int rows = y1 - y0;
    if (rows <= 0) return ESP_OK;
    uint16_t *b = p->buf[p->buf_idx];
    int n = rows * EYE_W;
    for (int i = 0; i < n; i++) {
        uint16_t v = b[i];
        b[i] = (uint16_t)((v >> 8) | (v << 8));
    }
    esp_err_t err = esp_lcd_panel_draw_bitmap(p->panel, 0, y0, EYE_W, y1, b);
    if (err != ESP_OK) return err;
    if (p->busy_n < 8) p->busy_q[p->busy_n++] = p->buf_idx;
    p->buf_idx ^= 1;
    return ESP_OK;
}
