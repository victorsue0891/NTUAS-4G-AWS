// ==================== led.c ====================
// WS2812B 狀態指示燈驅動 (RMT TX)

#include "led.h"
#include "board_pins.h"

#include <string.h>
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "LED";

#define LED_BRIGHTNESS  50  // 0-255

// WS2812B 時序 (奈秒)
#define WS2812_T0H_NS  350
#define WS2812_T0L_NS  800
#define WS2812_T1H_NS  700
#define WS2812_T1L_NS  600
#define WS2812_RESET_NS 50000

// 閃爍週期
#define BLINK_HALF_PERIOD_MS 250

// 顏色定義 (RGB 順序: {Red, Green, Blue})
static const uint8_t COLOR_GREEN[]  = {0, LED_BRIGHTNESS, 0};
static const uint8_t COLOR_YELLOW[] = {LED_BRIGHTNESS, LED_BRIGHTNESS, 0};
static const uint8_t COLOR_ORANGE[] = {LED_BRIGHTNESS, LED_BRIGHTNESS / 3, 0};
static const uint8_t COLOR_RED[]    = {LED_BRIGHTNESS, 0, 0};
static const uint8_t COLOR_OFF[]    = {0, 0, 0};

static rmt_channel_handle_t s_rmt_chan = NULL;
static rmt_encoder_handle_t s_encoder = NULL;
static led_state_t s_state = LED_STATE_OK;
static bool s_blink_on = true;
static uint32_t s_last_blink = 0;

// ==================== WS2812 bytes encoder 回呼 ====================

typedef struct {
    rmt_encoder_t base;
    rmt_encoder_t *bytes_encoder;
    rmt_encoder_t *copy_encoder;
    int state;
    rmt_symbol_word_t reset_code;
} ws2812_encoder_t;

static size_t ws2812_encode(rmt_encoder_t *encoder, rmt_channel_handle_t channel,
                            const void *primary_data, size_t data_size,
                            rmt_encode_state_t *ret_state)
{
    ws2812_encoder_t *ws = __containerof(encoder, ws2812_encoder_t, base);
    rmt_encode_state_t session_state = RMT_ENCODING_RESET;
    size_t encoded_symbols = 0;

    switch (ws->state) {
    case 0:
        encoded_symbols += ws->bytes_encoder->encode(ws->bytes_encoder, channel,
                           primary_data, data_size, &session_state);
        if (session_state & RMT_ENCODING_COMPLETE) {
            ws->state = 1;
            session_state = RMT_ENCODING_RESET;
        }
        if (session_state & RMT_ENCODING_MEM_FULL) {
            *ret_state = (rmt_encode_state_t)RMT_ENCODING_MEM_FULL;
            return encoded_symbols;
        }
        // fall through
    case 1:
        encoded_symbols += ws->copy_encoder->encode(ws->copy_encoder, channel,
                           &ws->reset_code, sizeof(ws->reset_code), &session_state);
        if (session_state & RMT_ENCODING_COMPLETE) {
            ws->state = RMT_ENCODING_RESET;
            *ret_state = (rmt_encode_state_t)RMT_ENCODING_COMPLETE;
        } else {
            *ret_state = (rmt_encode_state_t)RMT_ENCODING_MEM_FULL;
        }
        return encoded_symbols;
    }
    *ret_state = (rmt_encode_state_t)RMT_ENCODING_COMPLETE;
    return encoded_symbols;
}

static esp_err_t ws2812_reset(rmt_encoder_t *encoder)
{
    ws2812_encoder_t *ws = __containerof(encoder, ws2812_encoder_t, base);
    ws->bytes_encoder->reset(ws->bytes_encoder);
    ws->copy_encoder->reset(ws->copy_encoder);
    ws->state = RMT_ENCODING_RESET;
    return ESP_OK;
}

static esp_err_t ws2812_del(rmt_encoder_t *encoder)
{
    ws2812_encoder_t *ws = __containerof(encoder, ws2812_encoder_t, base);
    rmt_del_encoder(ws->bytes_encoder);
    rmt_del_encoder(ws->copy_encoder);
    free(ws);
    return ESP_OK;
}

// 10 MHz = 100ns/tick，直接用奈秒除以 100 得到 tick 數
#define NS_TO_TICKS(ns) ((ns) / 100)

static esp_err_t ws2812_encoder_new(rmt_encoder_handle_t *out, uint32_t resolution_hz)
{
    ws2812_encoder_t *ws = calloc(1, sizeof(ws2812_encoder_t));
    if (!ws) return ESP_ERR_NO_MEM;

    ws->base.encode = ws2812_encode;
    ws->base.reset  = ws2812_reset;
    ws->base.del    = ws2812_del;

    rmt_bytes_encoder_config_t bytes_cfg = {
        .bit0 = {
            .duration0 = NS_TO_TICKS(WS2812_T0H_NS),
            .level0 = 1,
            .duration1 = NS_TO_TICKS(WS2812_T0L_NS),
            .level1 = 0,
        },
        .bit1 = {
            .duration0 = NS_TO_TICKS(WS2812_T1H_NS),
            .level0 = 1,
            .duration1 = NS_TO_TICKS(WS2812_T1L_NS),
            .level1 = 0,
        },
        .flags.msb_first = 1,
    };
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&bytes_cfg, &ws->bytes_encoder));

    rmt_copy_encoder_config_t copy_cfg = {};
    ESP_ERROR_CHECK(rmt_new_copy_encoder(&copy_cfg, &ws->copy_encoder));

    uint32_t reset_ticks = NS_TO_TICKS(WS2812_RESET_NS);
    ws->reset_code = (rmt_symbol_word_t){
        .duration0 = reset_ticks / 2,
        .level0 = 0,
        .duration1 = reset_ticks / 2,
        .level1 = 0,
    };

    *out = &ws->base;
    return ESP_OK;
}

// ==================== 發送顏色 ====================
static void led_send_color(const uint8_t grb[3])
{
    if (!s_rmt_chan || !s_encoder) return;

    rmt_transmit_config_t tx_cfg = {.loop_count = 0};
    rmt_transmit(s_rmt_chan, s_encoder, grb, 3, &tx_cfg);
    rmt_tx_wait_all_done(s_rmt_chan, 100);
}

// ==================== 公開 API ====================

void led_init(void)
{
    ESP_LOGI(TAG, "Initializing WS2812B on GPIO%d...", RGB_LED_PIN);

    uint32_t resolution_hz = 10000000; // 10 MHz → 100ns 精度

    rmt_tx_channel_config_t chan_cfg = {
        .gpio_num = RGB_LED_PIN,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = resolution_hz,
        .mem_block_symbols = 64,
        .trans_queue_depth = 4,
    };
    esp_err_t err = rmt_new_tx_channel(&chan_cfg, &s_rmt_chan);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "RMT channel failed: %s", esp_err_to_name(err));
        return;
    }

    err = ws2812_encoder_new(&s_encoder, resolution_hz);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Encoder failed: %s", esp_err_to_name(err));
        return;
    }

    rmt_enable(s_rmt_chan);

    // 開機自檢：紅→綠→藍 各 500ms
    const uint8_t test_r[] = {LED_BRIGHTNESS, 0, 0};
    const uint8_t test_g[] = {0, LED_BRIGHTNESS, 0};
    const uint8_t test_b[] = {0, 0, LED_BRIGHTNESS};
    ESP_LOGI(TAG, "LED test: RED");
    led_send_color(test_r);
    vTaskDelay(pdMS_TO_TICKS(500));
    ESP_LOGI(TAG, "LED test: GREEN");
    led_send_color(test_g);
    vTaskDelay(pdMS_TO_TICKS(500));
    ESP_LOGI(TAG, "LED test: BLUE");
    led_send_color(test_b);
    vTaskDelay(pdMS_TO_TICKS(500));
    led_send_color(COLOR_OFF);

    ESP_LOGI(TAG, "WS2812B initialized");
}

void led_set_state(led_state_t state)
{
    if (state != s_state) {
        s_state = state;
        s_blink_on = true;
        s_last_blink = 0;
    }
}

void led_update(void)
{
    if (!s_rmt_chan) return;

    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;

    switch (s_state) {
    case LED_STATE_HW_ERROR:
        led_send_color(COLOR_RED);
        break;
    case LED_STATE_SENSOR_OFFLINE:
        if (now - s_last_blink >= BLINK_HALF_PERIOD_MS) {
            s_blink_on = !s_blink_on;
            s_last_blink = now;
        }
        led_send_color(s_blink_on ? COLOR_YELLOW : COLOR_OFF);
        break;
    case LED_STATE_UPLOAD_FAIL:
        if (now - s_last_blink >= BLINK_HALF_PERIOD_MS) {
            s_blink_on = !s_blink_on;
            s_last_blink = now;
        }
        led_send_color(s_blink_on ? COLOR_ORANGE : COLOR_OFF);
        break;
    case LED_STATE_OK:
    default:
        led_send_color(COLOR_GREEN);
        break;
    }
}
