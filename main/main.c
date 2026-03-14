#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "lvgl.h"

/* Pin Assignment */
#define PIN_SCLK 12
#define PIN_MOSI 11
#define PIN_CS   8
#define PIN_RST  10
#define PIN_DC   9
#define PIN_BLK  13

#define LCD_H_RES 480
#define LCD_V_RES 320
#define SPI_HOST  SPI2_HOST

#define DRAW_LINES 20
#define LV_BUF_SIZE (LCD_H_RES * DRAW_LINES)
#define SPI_BUF_SIZE (LCD_H_RES * DRAW_LINES * 3)

static spi_device_handle_t spi;
static uint8_t *tbuf;

static void lcd_cmd(uint8_t cmd) {
    gpio_set_level(PIN_DC, 0);
    spi_transaction_t t = { .length = 8, .tx_buffer = &cmd };
    spi_device_polling_transmit(spi, &t);
}

static void lcd_data(const uint8_t *data, int len) {
    if (len == 0) return;
    gpio_set_level(PIN_DC, 1);
    spi_transaction_t t = { .length = len * 8, .tx_buffer = data };
    spi_device_polling_transmit(spi, &t);
}

static void ili9488_init(void) {
    gpio_set_level(PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_set_level(PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    // Positive Gamma Control (Maximum contrast)
    lcd_cmd(0xE0); lcd_data((uint8_t[]){0x00, 0x07, 0x0F, 0x0D, 0x1B, 0x0A, 0x3C, 0x78, 0x4A, 0x07, 0x0E, 0x09, 0x1B, 0x1E, 0x0F}, 15);
    // Negative Gamma Control
    lcd_cmd(0xE1); lcd_data((uint8_t[]){0x00, 0x22, 0x24, 0x06, 0x12, 0x07, 0x36, 0x47, 0x47, 0x06, 0x0A, 0x07, 0x30, 0x37, 0x0F}, 15);
    
    lcd_cmd(0xC0); lcd_data((uint8_t[]){0x10, 0x10}, 2); // Power Control 1
    lcd_cmd(0xC1); lcd_data((uint8_t[]){0x41}, 1);       // Power Control 2
    lcd_cmd(0xC5); lcd_data((uint8_t[]){0x00, 0x22, 0x80}, 3); // VCOM (Increased for brightness)
    
    lcd_cmd(0x36); lcd_data((uint8_t[]){0x28}, 1); 
    lcd_cmd(0x3A); lcd_data((uint8_t[]){0x66}, 1); 
    lcd_cmd(0xB0); lcd_data((uint8_t[]){0x00}, 1);
    lcd_cmd(0xB1); lcd_data((uint8_t[]){0xB0}, 1); // Frame rate 60Hz
    lcd_cmd(0xB4); lcd_data((uint8_t[]){0x02}, 1);
    lcd_cmd(0xB6); lcd_data((uint8_t[]){0x02, 0x02, 0x3B}, 3);
    lcd_cmd(0xE9); lcd_data((uint8_t[]){0x00}, 1);
    lcd_cmd(0xF7); lcd_data((uint8_t[]){0xA9, 0x51, 0x2C, 0x82}, 4);
    
    lcd_cmd(0x11); // Sleep Out
    vTaskDelay(pdMS_TO_TICKS(120));
    lcd_cmd(0x29); // Display ON
}

static void lvgl_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    uint32_t x1 = area->x1;
    uint32_t y1 = area->y1;
    uint32_t x2 = area->x2;
    uint32_t y2 = area->y2;

    lcd_cmd(0x2A); 
    lcd_data((uint8_t[]){x1 >> 8, x1 & 0xFF, x2 >> 8, x2 & 0xFF}, 4);
    lcd_cmd(0x2B);
    lcd_data((uint8_t[]){y1 >> 8, y1 & 0xFF, y2 >> 8, y2 & 0xFF}, 4);
    lcd_cmd(0x2C); 

    uint32_t len = (x2 - x1 + 1) * (y2 - y1 + 1);
    lv_color16_t *src = (lv_color16_t *)px_map;

    for (uint32_t i = 0; i < len; i++) {
        // Bit-filling (spreading 5/6 bits to 8 bits for full range)
        tbuf[i * 3 + 0] = (src[i].red << 3) | (src[i].red >> 2); 
        tbuf[i * 3 + 1] = (src[i].green << 2) | (src[i].green >> 4);
        tbuf[i * 3 + 2] = (src[i].blue << 3) | (src[i].blue >> 2);
    }

    gpio_set_level(PIN_DC, 1);
    spi_transaction_t t = {
        .length = len * 3 * 8,
        .tx_buffer = tbuf,
    };
    spi_device_polling_transmit(spi, &t);
    lv_display_flush_ready(disp);
}

#define FRAME_W 95
#define FRAME_H 170
#define FRAME_CNT 8
LV_IMAGE_DECLARE(stalin_sheet);

static void stalin_sync_walk_cb(void * obj, int32_t x_pos) {
    lv_obj_t *cont = (lv_obj_t *)obj;
    lv_obj_t *img = lv_obj_get_child(cont, 0);
    static int32_t last_x = 0;
    static int dir_offset = 0;
    lv_obj_set_x(cont, x_pos);
    if (x_pos > last_x) dir_offset = 0;
    else if (x_pos < last_x) dir_offset = 8;
    int frame_idx = (abs(x_pos) / 6) % FRAME_CNT; 
    lv_image_set_offset_x(img, -((frame_idx + dir_offset) * FRAME_W));
    last_x = x_pos;
}

void create_stalin_walk(lv_obj_t *scr) {
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0); 
    lv_obj_t *cont = lv_obj_create(scr);
    lv_obj_set_size(cont, FRAME_W, FRAME_H);
    lv_obj_set_style_border_width(cont, 0, 0);
    lv_obj_set_style_pad_all(cont, 0, 0);
    lv_obj_set_style_radius(cont, 0, 0);
    lv_obj_set_style_bg_opa(cont, 0, 0); 
    lv_obj_set_style_clip_corner(cont, true, 0);
    lv_obj_set_scrollbar_mode(cont, LV_SCROLLBAR_MODE_OFF);
    lv_obj_align(cont, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *img = lv_image_create(cont);
    lv_image_set_src(img, &stalin_sheet);
    lv_obj_align(img, LV_ALIGN_TOP_LEFT, 0, 0); 

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, cont);
    lv_anim_set_values(&a, 0, LCD_H_RES - FRAME_W); 
    lv_anim_set_duration(&a, 3500);
    lv_anim_set_playback_duration(&a, 3500);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_exec_cb(&a, stalin_sync_walk_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
}

static uint32_t my_tick_get_cb(void) {
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

void display_task(void *pvParameters) {
    gpio_set_direction(PIN_DC, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_RST, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_BLK, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_BLK, 1);

    spi_bus_config_t buscfg = {
        .miso_io_num = -1, .mosi_io_num = PIN_MOSI, .sclk_io_num = PIN_SCLK,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = SPI_BUF_SIZE + 100
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI_HOST, &buscfg, SPI_DMA_CH_AUTO));

    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 40 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = PIN_CS,
        .queue_size = 7,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(SPI_HOST, &devcfg, &spi));

    tbuf = heap_caps_malloc(SPI_BUF_SIZE, MALLOC_CAP_DMA);
    ili9488_init();

    lv_init();
    lv_tick_set_cb(my_tick_get_cb);

    lv_display_t *disp = lv_display_create(LCD_H_RES, LCD_V_RES);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(disp, lvgl_flush_cb);

    uint16_t *buf = heap_caps_malloc(LV_BUF_SIZE * sizeof(uint16_t), MALLOC_CAP_DMA);
    lv_display_set_buffers(disp, buf, NULL, LV_BUF_SIZE * sizeof(uint16_t), LV_DISPLAY_RENDER_MODE_PARTIAL);

    create_stalin_walk(lv_screen_active());

    while (1) {
        uint32_t sleep_ms = lv_timer_handler();
        sleep_ms = (sleep_ms < 10)?10:( (sleep_ms>100)?100:sleep_ms );
        vTaskDelay(pdMS_TO_TICKS(sleep_ms));
    }
}

void app_main(void) {
    xTaskCreatePinnedToCore(display_task, "display", 8192, NULL, 10, NULL, 1);
}