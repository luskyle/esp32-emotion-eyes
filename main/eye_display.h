#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define EYE_BAND_ROWS 16

typedef struct {
    esp_lcd_panel_handle_t panel;
    esp_lcd_panel_io_handle_t io;
    SemaphoreHandle_t done_sem;
    uint16_t *buf[2];          /* ping-pong band buffers (internal RAM) */
    int buf_idx;               /* next buffer to render into */
    int busy_q[8];             /* FIFO of buffer indices still on the bus */
    int busy_n;
    int x_gap, y_gap;
} EyePanel;

esp_err_t eye_display_init(EyePanel *left, EyePanel *right);
void eye_display_backlight(int percent);
/* Render one band into the next free ping-pong buffer and start DMA.
 * Returns the buffer to render into and its y range via out params. */
uint16_t *eye_panel_band_buf(EyePanel *p, int *y0, int *y1, int band_rows);
esp_err_t eye_panel_band_start(EyePanel *p, int y0, int y1);
void eye_panel_wait(EyePanel *p);
