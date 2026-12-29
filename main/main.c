/*
 * Emotion eyes for ESP32-S3-DualEye-LCD-1.28.
 *
 * Own renderer (no LVGL): two 240x240 GC9A01 round LCDs, one blue tech-anime iris orb.
 *
 * Controls:
 *   BOOT button (GPIO0): short press = next emotion, long press = toggle auto cycle
 *   USB serial (115200 8N1): line-based command protocol, see eye_protocol.c
 *               (legacy single-character commands 0-9/n/h are still accepted)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"

#include "eye_core.h"
#include "eye_display.h"
#include "eye_protocol.h"

static const char *TAG = "emotion_eyes";

#define BOOT_GPIO 0
#define FRAME_MS 50                     /* ~20 fps target */

static EyePanel s_left, s_right;
static EmotionEngine s_engine;
static EyeProtocol s_proto;
static const FrameState *g_fs;
static const RenderPal *g_rp;
static SemaphoreHandle_t g_frame_start, g_right_done;

/* Right-eye renderer: pinned to core 1 so both eyes are drawn in parallel. */
static void right_render_task(void *arg)
{
    while (1) {
        xSemaphoreTake(g_frame_start, portMAX_DELAY);
        int by0, by1;
        for (int y0 = 0; y0 < EYE_H; y0 += EYE_BAND_ROWS) {
            int y1 = y0 + EYE_BAND_ROWS;
            if (y1 > EYE_H) y1 = EYE_H;
            int rows = y1 - y0;
            uint16_t *br = eye_panel_band_buf(&s_right, &by0, &by1, rows);
            eye_render_band(br, y0, y1, g_fs, 1, g_rp);
            eye_panel_band_start(&s_right, y0, y1);
        }
        eye_panel_wait(&s_right);
        xSemaphoreGive(g_right_done);
    }
}

static void log_heap(const char *where)
{
    ESP_LOGI(TAG, "%s: internal free=%u, psram free=%u", where,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static int set_backlight_cb(int pct)
{
    eye_display_backlight(pct);
    return 0;
}

static void serial_task(void *arg)
{
    usb_serial_jtag_driver_config_t cfg = {
        .rx_buffer_size = 256,
        .tx_buffer_size = 256,
    };
    if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) {
        ESP_LOGW(TAG, "usb serial jtag driver install failed");
        vTaskDelete(NULL);
        return;
    }
    uint8_t buf[64];
    while (1) {
        int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(100));
        for (int i = 0; i < n; i++) {
            char resp[EYE_PROTO_MAX_RESP];
            if (eye_proto_feed(&s_proto, (char)buf[i], resp, sizeof(resp))) {
                printf("%s\n", resp);
            }
        }
    }
}

static void button_task(void *arg)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    int last = 1;
    int64_t down_at = 0;
    int long_fired = 0;
    while (1) {
        int level = gpio_get_level(BOOT_GPIO);
        if (last == 1 && level == 0) {
            down_at = esp_timer_get_time();
            long_fired = 0;
        } else if (level == 0 && last == 0) {
            if (!long_fired && (esp_timer_get_time() - down_at) > 700000) {
                long_fired = 1;
                s_engine.auto_mode = !s_engine.auto_mode;
                printf("OK AUTO %d\n", s_engine.auto_mode);
            }
        } else if (last == 0 && level == 1) {
            int64_t held = esp_timer_get_time() - down_at;
            if (!long_fired && held > 30000) {
                emotion_next(&s_engine);
                printf("OK EMO %d %s\n", s_engine.emotion, EMO_NAMES[s_engine.emotion]);
            }
        }
        last = level;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "starting emotion eyes");
    log_heap("boot");

    /* Validate the renderer before touching the displays. */
    eye_render_init();
    emotion_init(&s_engine);
    s_engine.auto_mode = 1;
    eye_proto_init(&s_proto, &s_engine, set_backlight_cb, EYE_BRIGHTNESS_DEFAULT);

    ESP_ERROR_CHECK(eye_display_init(&s_left, &s_right));
    log_heap("display ready");

    xTaskCreate(serial_task, "eye_serial", 4096, NULL, 4, NULL);
    xTaskCreate(button_task, "eye_button", 3072, NULL, 4, NULL);

    static FrameState fs;
    static RenderPal rp;

    /* shared frame data for the right-eye task */
    g_fs = &fs;
    g_rp = &rp;
    g_frame_start = xSemaphoreCreateCounting(4, 0);
    g_right_done = xSemaphoreCreateCounting(4, 0);
    xTaskCreatePinnedToCore(right_render_task, "eye_right", 6144, NULL, 5, NULL, 1);

    int64_t next_frame = esp_timer_get_time();
    int64_t last_frame = next_frame;
    uint32_t frames = 0;
    int64_t fps_t0 = next_frame;
    int64_t t_render = 0;

    while (1) {
        int64_t now = esp_timer_get_time();
        float dt = (float)(now - last_frame) * 1e-6f;
        last_frame = now;
        if (dt > 0.25f) dt = 0.25f;

        emotion_tick(&s_engine, dt);
        memset(&fs, 0, sizeof(fs));
        emotion_frame(&s_engine, &fs);
        eye_palette_build(&rp, &fs);

        int64_t t0 = esp_timer_get_time();
        xSemaphoreGive(g_frame_start);   /* wake the right-eye renderer */

        int by0, by1;
        for (int y0 = 0; y0 < EYE_H; y0 += EYE_BAND_ROWS) {
            int y1 = y0 + EYE_BAND_ROWS;
            if (y1 > EYE_H) y1 = EYE_H;
            int rows = y1 - y0;
            uint16_t *bl = eye_panel_band_buf(&s_left, &by0, &by1, rows);
            eye_render_band(bl, y0, y1, &fs, 0, &rp);
            eye_panel_band_start(&s_left, y0, y1);
        }
        eye_panel_wait(&s_left);

        /* wait for the right eye task to finish its frame */
        xSemaphoreTake(g_right_done, pdMS_TO_TICKS(1000));
        int64_t t1 = esp_timer_get_time();
        t_render += t1 - t0;

        frames++;
        if (now - fps_t0 >= 5000000) {
            float secs = (float)(now - fps_t0) * 1e-6f;
            float fps = (float)frames / secs;
            s_proto.fps = fps;
            ESP_LOGI(TAG, "fps %.1f  frame=%dms  emotion=%s  auto=%d",
                     (double)fps, (int)(t_render / 1000 / (frames ? frames : 1)),
                     EMO_NAMES[s_engine.emotion], s_engine.auto_mode);
            t_render = 0;
            frames = 0;
            fps_t0 = now;
        }

        next_frame += FRAME_MS * 1000LL;
        int64_t sleep_us = next_frame - esp_timer_get_time();
        if (sleep_us > 0) {
            vTaskDelay(pdMS_TO_TICKS(sleep_us / 1000));
        } else {
            next_frame = esp_timer_get_time();
        }
    }
}
