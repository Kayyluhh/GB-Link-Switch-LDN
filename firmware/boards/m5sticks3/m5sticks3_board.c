/* M5Stack StickS3 board support: the screen, the two buttons and the battery.
 *
 * Pins are from M5Stack's StickS3 schematic (K150, V0.6). The power chip's registers, the
 * screen's start-up commands and its place in the controller's memory follow M5Stack's own
 * drivers (M5PM1, M5GFX, M5Unified; all MIT).
 *
 * The bridge's task fills a view of the bridge ten times a second and copies it out;
 * everything slow (I2C, the screen, NVS) runs in a low-priority task of its own, so the
 * bridge's 16.7 ms tick never waits for it.
 *
 *   Front button: next page; held for a second: the menu. Side
 *   button: brightness; held for a second: turn the picture around. The power button belongs to the power chip: one click resets, two turn off.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "crash_report.h"
#include "ldn_control.h"
#include "ldn_keys.h"
#include "ldn_session.h"
#include "ldn_wire.h"
#include "pico_link.h"
#include "stick_ui.h"

#define PIN_LCD_MOSI 39
#define PIN_LCD_SCK 40
#define PIN_LCD_CS 41
#define PIN_LCD_DC 45
#define PIN_LCD_RST 21
#define PIN_LCD_BACKLIGHT 38
#define PIN_SDA 47
#define PIN_SCL 48
#define PIN_KEY1 11   /* front, low while pressed */
#define PIN_KEY2 12   /* side, low while pressed */

/* A free controller: the adapter on this chip's own pins has SPI2. */
#define LCD_SPI SPI3_HOST
#define LCD_HZ 40000000
/* The screen is drawn in bands, whose rows divide its height: nine of 7,200 bytes on its
   side, ten of 6,480 upright. */
#define BAND_ROWS 15
#define BAND_ROWS_TALL 24
#define BAND_PIXELS (BAND_ROWS * STICK_UI_WIDTH)
_Static_assert(BAND_ROWS_TALL * STICK_UI_HEIGHT <= BAND_PIXELS, "either band fits the buffer");

static const char *TAG = "sticks3";

/* ---- the M5PM1 power chip --------------------------------------------------- */

#define PM1_ADDRESS 0x6e
#define PM1_POWER_SOURCE 0x04   /* bit 0: USB */
#define PM1_POWER_CONFIG 0x06   /* bits 0 to 3: charging, 5 V converter, 3.3 V, 5 V out */
#define PM1_I2C_CONFIG 0x09     /* low bits: idle seconds before the chip sleeps, 0 never */
#define PM1_GPIO_MODE 0x10      /* 1: output */
#define PM1_GPIO_OUT 0x11
#define PM1_GPIO_IN 0x12
#define PM1_GPIO_DRIVE 0x13     /* 1: open drain */
#define PM1_GPIO_FUNCTION 0x16  /* two bits a pin, 0: GPIO */
#define PM1_BATTERY_MV 0x22     /* two bytes, low first */
#define PM1_CHARGING_PIN 0      /* low while the cell charges */
#define PM1_SCREEN_PIN 2        /* high: power for the screen */

/* I2C on two GPIOs, about 60 kHz, only from the screen's task: no interrupt and no wait
   that the lines can hold up. The power chip is not reset with this one, so a reset in the
   middle of a transfer (a USB host's, say) can leave it holding SDA. The chip's I2C
   peripheral would bring an interrupt on the bridge's and Wi-Fi's core. */
#define I2C_HALF_US 5
#define I2C_STRETCH_US 2000
#define PM1_SETTLE_US 500   /* between a write and what follows it, as M5Stack's library waits */

static bool s_pm1_ready;

/* Changed while SCL is low, then given time to settle: a released line only rises as fast
   as its pull-up charges it, and the power chip reads it as SCL goes high. */
static void sda(bool high)
{
    gpio_set_level(PIN_SDA, high);
    esp_rom_delay_us(I2C_HALF_US);
}

/* Released, SCL is high once the power chip lets go of it too. */
static bool scl(bool high)
{
    gpio_set_level(PIN_SCL, high);
    esp_rom_delay_us(I2C_HALF_US);
    for (int waited = 0; high && !gpio_get_level(PIN_SCL); ++waited)
    {
        if (waited >= I2C_STRETCH_US) return false;
        esp_rom_delay_us(1);
    }
    return true;
}

static bool i2c_start(void)
{
    sda(true);
    if (!scl(true) || !gpio_get_level(PIN_SDA)) return false;
    sda(false);
    return scl(false);
}

static void i2c_stop(void)
{
    sda(false);
    scl(true);
    sda(true);
}

/* One bit each way: a released SDA (high) reads what the power chip sends. */
static bool i2c_bit(bool out, bool *in)
{
    sda(out);
    if (!scl(true)) return false;
    *in = gpio_get_level(PIN_SDA);
    return scl(false);
}

static bool i2c_put(uint8_t byte)
{
    bool in;
    for (int bit = 7; bit >= 0; --bit)
        if (!i2c_bit(byte >> bit & 1, &in)) return false;
    return i2c_bit(true, &in) && !in;   /* low: acknowledged */
}

static bool i2c_get(uint8_t *byte, bool last)
{
    bool in;
    *byte = 0;
    for (int bit = 0; bit < 8; ++bit)
    {
        if (!i2c_bit(true, &in)) return false;
        *byte = (uint8_t)(*byte << 1 | in);
    }
    return i2c_bit(last, &in);
}

static void i2c_setup(void)
{
    gpio_set_level(PIN_SDA, 1);
    gpio_set_level(PIN_SCL, 1);
    const gpio_config_t lines = {
        .pin_bit_mask = 1ULL << PIN_SDA | 1ULL << PIN_SCL,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&lines);
    /* A transfer cut short is clocked to its end, until the power chip lets go of SDA. */
    for (int i = 0; i < 9 && !gpio_get_level(PIN_SDA); ++i) { scl(false); scl(true); }
    scl(false);
    i2c_stop();
}

static bool pm1_read(uint8_t reg, uint8_t *out, size_t length)
{
    bool ok = i2c_start() && i2c_put(PM1_ADDRESS << 1) && i2c_put(reg) &&
              i2c_start() && i2c_put(PM1_ADDRESS << 1 | 1);
    for (size_t i = 0; ok && i < length; ++i) ok = i2c_get(&out[i], i + 1 == length);
    i2c_stop();
    return ok;
}

static bool pm1_write(uint8_t reg, uint8_t value)
{
    const bool ok = i2c_start() && i2c_put(PM1_ADDRESS << 1) && i2c_put(reg) && i2c_put(value);
    i2c_stop();
    esp_rom_delay_us(PM1_SETTLE_US);
    return ok;
}

/* Nothing is written unless the read worked: PM1_POWER_CONFIG also holds this chip's own
   supply. */
static bool pm1_change(uint8_t reg, uint8_t clear, uint8_t set)
{
    for (int attempt = 0; attempt < 5; ++attempt)
    {
        if (attempt) vTaskDelay(pdMS_TO_TICKS(5));
        uint8_t value;
        if (!pm1_read(reg, &value, 1)) continue;
        const uint8_t wanted = (uint8_t)((value & ~clear) | set);
        if (wanted == value) return true;
        /* Read back on the next pass: true only once the register holds it. */
        pm1_write(reg, wanted);
    }
    return false;
}

static bool power_start(void)
{
    i2c_setup();
    /* The chip may be asleep, and it may take most of a second to answer. */
    int tries = 100;
    while (!pm1_write(PM1_I2C_CONFIG, 0))
    {
        if (--tries == 0) return false;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    /* Charging, the 5 V converter and the 3.3 V rail on. No 5 V out on the Grove port: a
       GB-Link there has its own supply. */
    bool ok = pm1_change(PM1_POWER_CONFIG, 1 << 3, 7);
    ok &= pm1_change(PM1_GPIO_FUNCTION, 3 << (2 * PM1_CHARGING_PIN) | 3 << (2 * PM1_SCREEN_PIN), 0);
    ok &= pm1_change(PM1_GPIO_MODE, 1 << PM1_CHARGING_PIN, 1 << PM1_SCREEN_PIN);
    ok &= pm1_change(PM1_GPIO_DRIVE, 1 << PM1_SCREEN_PIN, 0);
    ok &= pm1_change(PM1_GPIO_OUT, 0, 1 << PM1_SCREEN_PIN);
    return ok;
}

/* Its power and GPIO registers, for the console: what the screen's supply depends on. */
static const uint8_t kPm1Shown[] = {PM1_POWER_CONFIG, PM1_GPIO_MODE, PM1_GPIO_OUT, PM1_GPIO_IN, PM1_GPIO_DRIVE, PM1_GPIO_FUNCTION};
static char s_pm1_report[64];

static void power_report(void)
{
    size_t at = 0;
    for (size_t i = 0; i < sizeof(kPm1Shown); ++i)
    {
        uint8_t value = 0;
        const bool ok = pm1_read(kPm1Shown[i], &value, 1);
        at += (size_t)snprintf(s_pm1_report + at, sizeof(s_pm1_report) - at, ok ? " %02x=%02x" : " %02x=--", kPm1Shown[i], value);
    }
}

typedef struct { int millivolts; bool usb, charging; } battery_t;

static void battery_read(battery_t *out)
{
    uint8_t cell[2], source, pins;
    if (!s_pm1_ready || !pm1_read(PM1_BATTERY_MV, cell, 2) || !pm1_read(PM1_POWER_SOURCE, &source, 1) ||
        !pm1_read(PM1_GPIO_IN, &pins, 1))
    {
        memset(out, 0, sizeof(*out));
        return;
    }
    out->millivolts = (cell[1] & 0x0f) << 8 | cell[0];
    /* The label shows hundredths of a volt; a steadier value redraws less. */
    out->millivolts -= out->millivolts % 10;
    out->usb = source & 1;
    out->charging = out->usb && !(pins & (1 << PM1_CHARGING_PIN));
}

/* ---- the ST7789 screen ------------------------------------------------------- */

static spi_device_handle_t s_lcd;
static DMA_ATTR uint16_t s_band[BAND_PIXELS];

/* Polling transfers: no interrupt on this core, which may be clocking a GBA. */
static void lcd_send(bool data, const void *bytes, size_t length)
{
    if (!length) return;
    spi_transaction_t t = {.length = length * 8};
    if (length <= 4)
    {
        t.flags = SPI_TRANS_USE_TXDATA;
        memcpy(t.tx_data, bytes, length);
    }
    else t.tx_buffer = bytes;
    gpio_set_level(PIN_LCD_DC, data);
    spi_device_polling_transmit(s_lcd, &t);
}

static void lcd_command(uint8_t command, const uint8_t *data, size_t length)
{
    static DMA_ATTR uint8_t held[16];
    lcd_send(false, &command, 1);
    if (length) memcpy(held, data, length);
    lcd_send(true, held, length);
}

#define LCD(command, ...)                                                      \
    do {                                                                       \
        const uint8_t data[] = {__VA_ARGS__};                                  \
        lcd_command(command, data, sizeof(data));                              \
    } while (0)

/* The four ways round, a quarter turn apart. The 135x240 glass sits at (52, 40) of the
   controller's 240x320 memory, and one column further when that is mirrored. */
static const struct { uint8_t order, left, top; bool tall; } kTurns[4] = {
    {0x6c, 40, 53, false}, {0xdc, 53, 40, true}, {0xb8, 40, 52, false}, {0x08, 52, 40, true},
};
static uint8_t s_turn;

static void lcd_orient(uint8_t turn)
{
    s_turn = turn & 3;
    LCD(0x36, kTurns[s_turn].order);
}

static bool lcd_start(void)
{
    const gpio_config_t outputs = {
        .pin_bit_mask = 1ULL << PIN_LCD_DC | 1ULL << PIN_LCD_RST,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&outputs);
    const spi_bus_config_t bus = {
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_LCD_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = sizeof(s_band),
    };
    const spi_device_interface_config_t device = {
        .clock_speed_hz = LCD_HZ,
        .mode = 0,
        .spics_io_num = PIN_LCD_CS,
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX,
    };
    if (spi_bus_initialize(LCD_SPI, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;
    if (spi_bus_add_device(LCD_SPI, &device, &s_lcd) != ESP_OK) return false;

    gpio_set_level(PIN_LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    LCD(0xb7, 0x35);
    LCD(0xbb, 0x28);
    LCD(0xc0, 0x0c);
    LCD(0xc2, 0x01, 0xff);
    LCD(0xc3, 0x10);
    LCD(0xc4, 0x20);
    LCD(0xd0, 0xa4, 0xa1);
    LCD(0xb0, 0x00, 0xc0);
    LCD(0xe0, 0xd0, 0x00, 0x02, 0x07, 0x0a, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0e, 0x12, 0x14, 0x17);
    LCD(0xe1, 0xd0, 0x00, 0x02, 0x07, 0x0a, 0x28, 0x31, 0x54, 0x47, 0x0e, 0x1c, 0x17, 0x1b, 0x1e);
    lcd_command(0x11, NULL, 0);   /* out of sleep */
    vTaskDelay(pdMS_TO_TICKS(130));
    LCD(0x3a, 0x55);              /* RGB565 */
    lcd_command(0x21, NULL, 0);   /* this glass shows colors inverted */
    return true;
}

/* One of these is what a picture shows; the rest stay NULL. */
typedef struct
{
    const stick_view_t *view;
    stick_page_t page;
    const stick_menu_t *menu;
    const char *const *lines;
    int count;
} picture_t;

static void lcd_draw(const picture_t *p)
{
    const bool tall = kTurns[s_turn].tall;
    const int width = tall ? STICK_UI_HEIGHT : STICK_UI_WIDTH, height = tall ? STICK_UI_WIDTH : STICK_UI_HEIGHT;
    const int rows = tall ? BAND_ROWS_TALL : BAND_ROWS;
    const int left = kTurns[s_turn].left, right = left + width - 1;
    for (int y = 0; y < height; y += rows)
    {
        if (p->menu) stick_ui_render_menu(p->menu, tall, y, rows, s_band);
        else if (p->lines) stick_ui_render_lines(p->lines, p->count, tall, y, rows, s_band);
        else stick_ui_render(p->view, p->page, tall, y, rows, s_band);
        const int top = kTurns[s_turn].top + y, bottom = top + rows - 1;
        LCD(0x2a, (uint8_t)(left >> 8), (uint8_t)left, (uint8_t)(right >> 8), (uint8_t)right);
        LCD(0x2b, (uint8_t)(top >> 8), (uint8_t)top, (uint8_t)(bottom >> 8), (uint8_t)bottom);
        lcd_command(0x2c, NULL, 0);
        lcd_send(true, s_band, (size_t)(width * rows) * sizeof(*s_band));
    }
}

static void backlight_start(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 256,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t channel = {
        .gpio_num = PIN_LCD_BACKLIGHT,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    ledc_timer_config(&timer);
    ledc_channel_config(&channel);
}

static void backlight_set(uint32_t duty)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

/* ---- the screen's task ------------------------------------------------------- */

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static stick_view_t s_shared;     /* the bridge's part of the view */
static bool s_shared_ready;
static atomic_bool s_power_ok, s_screen_ok;
static crash_report_t s_crash;
static atomic_bool s_crashed;     /* and its report is still on the screen */

/* The last level is off. On battery the picture dims once nothing has changed for a while. */
static const uint8_t kBrightness[] = {40, 110, 255, 0};
#define BRIGHTNESS_LEVELS (sizeof(kBrightness) / sizeof(kBrightness[0]))
#define DIM_DUTY 20
#define DIM_AFTER_MS 60000
#define HOLD_MS 1000
#define MENU_IDLE_MS 60000

static struct { uint8_t brightness, turn; } s_settings = {.brightness = 1};

static void settings_load(void)
{
    nvs_handle_t nvs;
    if (nvs_open("sticks3", NVS_READONLY, &nvs) != ESP_OK) return;
    nvs_get_u8(nvs, "brightness", &s_settings.brightness);
    /* Earlier builds only knew two ways round. */
    uint8_t flipped = 0;
    nvs_get_u8(nvs, "flipped", &flipped);
    if (nvs_get_u8(nvs, "turn", &s_settings.turn) != ESP_OK || s_settings.turn > 3) s_settings.turn = flipped ? 2 : 0;
    nvs_close(nvs);
    if (s_settings.brightness >= BRIGHTNESS_LEVELS) s_settings.brightness = 1;
}

static void settings_save(void)
{
    nvs_handle_t nvs;
    if (nvs_open("sticks3", NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_u8(nvs, "brightness", s_settings.brightness);
    nvs_set_u8(nvs, "turn", s_settings.turn);
    nvs_commit(nvs);
    nvs_close(nvs);
}

/* The GB-Link's two wires, chosen in the menu. Read once, as the link starts, so a change
   takes effect with a restart. */
int bridge_board_link_pin(bool rx)
{
    static int pins[2];
    if (!pins[0])
    {
        uint8_t tx_pin = 0, rx_pin = 0;
        nvs_handle_t nvs;
        if (nvs_open("sticks3", NVS_READONLY, &nvs) == ESP_OK)
        {
            nvs_get_u8(nvs, "link_tx", &tx_pin);
            nvs_get_u8(nvs, "link_rx", &rx_pin);
            nvs_close(nvs);
        }
        const bool chosen = stick_menu_valid(tx_pin, rx_pin);
        pins[1] = chosen ? rx_pin : CONFIG_PICO_LINK_RX_GPIO;
        pins[0] = chosen ? tx_pin : CONFIG_PICO_LINK_TX_GPIO;
    }
    return pins[rx];
}

static bool link_pins_save(int tx_pin, int rx_pin)
{
    nvs_handle_t nvs;
    if (nvs_open("sticks3", NVS_READWRITE, &nvs) != ESP_OK) return false;
    const bool ok = nvs_set_u8(nvs, "link_tx", (uint8_t)tx_pin) == ESP_OK &&
                    nvs_set_u8(nvs, "link_rx", (uint8_t)rx_pin) == ESP_OK && nvs_commit(nvs) == ESP_OK;
    nvs_close(nvs);
    return ok;
}

typedef struct { int pin; int64_t down_ms; bool held; } button_t;
typedef enum { PRESS_NONE, PRESS_SHORT, PRESS_LONG } press_t;

/* Read every 20 ms, longer than the contacts bounce. */
static press_t button_poll(button_t *b, int64_t now)
{
    if (!gpio_get_level(b->pin))
    {
        if (!b->down_ms) { b->down_ms = now; b->held = false; }
        else if (!b->held && now - b->down_ms >= HOLD_MS) { b->held = true; return PRESS_LONG; }
        return PRESS_NONE;
    }
    const bool released = b->down_ms && !b->held;
    b->down_ms = 0;
    return released ? PRESS_SHORT : PRESS_NONE;
}

static void screen_task(void *arg)
{
    (void)arg;
    for (int i = 0; i < 3 && !s_pm1_ready; ++i) s_pm1_ready = power_start();
    power_report();
    atomic_store(&s_power_ok, s_pm1_ready);
    if (!s_pm1_ready) ESP_LOGE(TAG, "the power chip did not take its settings:%s", s_pm1_report);
    vTaskDelay(pdMS_TO_TICKS(100));   /* the screen's supply settles */
    backlight_start();
    if (!lcd_start())
    {
        ESP_LOGE(TAG, "the screen could not be set up");
        vTaskDelete(NULL);
    }
    atomic_store(&s_screen_ok, true);
    static stick_view_t view, shown;
    static stick_status_t status, shown_status;
    lcd_orient(s_settings.turn);
    if (s_crashed)
    {
        const char *lines[CRASH_LINES];
        for (int i = 0; i < CRASH_LINES; ++i) lines[i] = s_crash.screen[i];
        if (kTurns[s_turn].tall) lcd_orient(0);   /* too wide to stand upright */
        lcd_draw(&(picture_t){.lines = lines, .count = CRASH_LINES});
        lcd_command(0x29, NULL, 0);
        backlight_set(kBrightness[1]);
        while (atomic_load(&s_crashed)) vTaskDelay(pdMS_TO_TICKS(20));
        lcd_orient(s_settings.turn);
    }
    /* On before the radio starts, so a start that fails can be told from a dead screen. */
    view.starting = true;
    view.version = "v" BRIDGE_VERSION;
    lcd_draw(&(picture_t){.view = &view, .page = STICK_PAGE_STATUS});
    lcd_command(0x29, NULL, 0);
    backlight_set(kBrightness[1]);
    /* The first view comes once the bridge runs. */
    bool ready = false;
    while (!ready)
    {
        vTaskDelay(pdMS_TO_TICKS(20));
        portENTER_CRITICAL(&s_lock);
        ready = s_shared_ready;
        portEXIT_CRITICAL(&s_lock);
    }

    button_t front = {.pin = PIN_KEY1}, side = {.pin = PIN_KEY2};
    stick_page_t page = STICK_PAGE_STATUS;
    stick_menu_t menu;
    bool in_menu = false;
    battery_t battery = {0};
    int64_t next_battery = 0, active_ms = 0, save_at = 0;
    int duty = -1;
    bool redraw = true;
    for (;; vTaskDelay(pdMS_TO_TICKS(20)))
    {
        const int64_t now = esp_timer_get_time() / 1000;
        if (now >= next_battery) { battery_read(&battery); next_battery = now + 2000; }
        portENTER_CRITICAL(&s_lock);
        view = s_shared;
        portEXIT_CRITICAL(&s_lock);
        view.battery_mv = battery.millivolts;
        view.usb = battery.usb;
        view.charging = battery.charging;

        stick_ui_status(&view, &status);
        if (memcmp(&status, &shown_status, sizeof(status)) != 0) { shown_status = status; active_ms = now; }
        const press_t next = button_poll(&front, now), bright = button_poll(&side, now);
        const bool dim = !view.usb && now - active_ms > DIM_AFTER_MS;
        if (next != PRESS_NONE || bright != PRESS_NONE)
        {
            active_ms = now;
            if (dim) redraw = true;   /* this press only wakes the screen */
            else if (in_menu)
            {
                stick_menu_result_t result = STICK_MENU_STAYS;
                if (next == PRESS_LONG) result = STICK_MENU_CLOSES;
                else if (next == PRESS_SHORT) stick_menu_next(&menu);
                else result = stick_menu_press(&menu);
                if (menu.rotation != s_settings.turn)   /* at once, and kept without a restart */
                {
                    s_settings.turn = menu.rotation;
                    lcd_orient(s_settings.turn);
                    save_at = now + 3000;
                }
                const int tx_pin = stick_menu_tx(&menu), rx_pin = stick_menu_rx(&menu);
                if (result == STICK_MENU_SAVES && stick_menu_changed(&menu))
                {
                    if (save_at) { settings_save(); save_at = 0; }
                    const bool saved = link_pins_save(tx_pin, rx_pin);
                    const char *line = saved ? "restarting" : "not saved";
                    lcd_draw(&(picture_t){.lines = &line, .count = 1});
                    vTaskDelay(pdMS_TO_TICKS(saved ? 300 : 2000));
                    if (saved) esp_restart();
                }
                if (result != STICK_MENU_STAYS) in_menu = false;
                redraw = true;
            }
            else if (next == PRESS_LONG)
            {
                /* Not over a session: saving restarts the board. */
                if (!view.bridge.linked)
                {
                    stick_menu_open(&menu, s_settings.turn, bridge_board_link_pin(false), bridge_board_link_pin(true));
                    in_menu = true;
                    redraw = true;
                }
            }
            else if (next == PRESS_SHORT) { page = (page + 1) % STICK_PAGE_COUNT; redraw = true; }
            else if (bright == PRESS_SHORT)
            {
                s_settings.brightness = (s_settings.brightness + 1) % BRIGHTNESS_LEVELS;
                save_at = now + 3000;
            }
            else if (bright == PRESS_LONG)
            {
                s_settings.turn = (s_settings.turn + 2) & 3;
                lcd_orient(s_settings.turn);
                save_at = now + 3000;
                redraw = true;
            }
        }
        if (in_menu && (view.bridge.linked || now - active_ms > MENU_IDLE_MS)) { in_menu = false; redraw = true; }
        /* Writing flash stops both cores for a moment: not in the middle of a session. */
        if (save_at && now >= save_at && !view.bridge.linked) { settings_save(); save_at = 0; }

        /* Counters are on the details page only: no redraw for them on the other. */
        if (page != STICK_PAGE_DETAILS)
            view.rx_frames = view.tx_frames = view.dropped = view.heap_kb = view.lowest_heap_kb = 0;
        if (in_menu)
        {
            if (redraw) lcd_draw(&(picture_t){.menu = &menu});
            redraw = false;
        }
        else if (redraw || memcmp(&view, &shown, sizeof(view)) != 0)
        {
            shown = view;
            redraw = false;
            lcd_draw(&(picture_t){.view = &view, .page = page});
        }
        int wanted = kBrightness[s_settings.brightness];
        if (now - active_ms > DIM_AFTER_MS && !view.usb && wanted > DIM_DUTY) wanted = DIM_DUTY;
        if (wanted != duty) { duty = wanted; backlight_set((uint32_t)duty); }
    }
}

/* ---- the bridge's hooks ------------------------------------------------------- */

const char *bridge_board_name(void) { return "m5sticks3"; }

/* Holds the start, and with it whatever crashed, while the report can be read. */
#define CRASH_SHOWN_MS 30000

static void crash_show(void)
{
    for (int ms = 0; ms < CRASH_SHOWN_MS; ms += 20)
    {
        if (ms % 1000 == 0) printf("%s", s_crash.console);
        vTaskDelay(pdMS_TO_TICKS(20));
        if (ms >= 1000 && (!gpio_get_level(PIN_KEY1) || !gpio_get_level(PIN_KEY2))) break;
    }
    atomic_store(&s_crashed, false);
}

void bridge_board_init(void)
{
    /* Early, for the way round the first picture is; app_main does it again and handles
       what can be wrong with it. */
    if (nvs_flash_init() == ESP_OK) settings_load();
    atomic_store(&s_crashed, crash_report_take(&s_crash));
    const gpio_config_t keys = {
        .pin_bit_mask = 1ULL << PIN_KEY1 | 1ULL << PIN_KEY2,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&keys);
    /* Lowest of this firmware's tasks, on the core Wi-Fi does not use. */
    xTaskCreatePinnedToCore(screen_task, "screen", 4096, NULL, 1, NULL, 1);
    if (s_crashed) crash_show();
}

/* A GB-Link takes up to a few seconds from power-up to its adapter's first report, and
   the wires may have to be tried the other way round. */
#define LINK_START_MS 10000

static stick_link_t link_state(int64_t now_ms)
{
    static int64_t waiting_since;
    stick_link_t link = STICK_LINK_WAITING;
    if (pico_link_port() == PICO_PORT_HOST) link = STICK_LINK_PAGE;
    else if (pico_link_wrong_cable()) link = STICK_LINK_WRONG_CABLE;
    else if (pico_link_gba_active()) link = STICK_LINK_GBA;
    else if (pico_link_on_board()) link = STICK_LINK_NONE;
    else if (pico_link_await_mode()) link = STICK_LINK_READY;
    if (link != STICK_LINK_WAITING) waiting_since = 0;
    else if (!waiting_since) waiting_since = now_ms;
    else if (now_ms - waiting_since > LINK_START_MS) link = STICK_LINK_SILENT;
    return link;
}

void bridge_board_poll(int64_t now_us)
{
    static int64_t next, next_slow, report_at;
    static stick_view_t view;   /* zeroed padding, so equal views compare equal */
    if (!report_at) report_at = now_us + 1000000;
    else if (report_at > 0 && now_us >= report_at)
    {
        report_at = -1;
        ldn_wire_printf("LDN_BOARD m5sticks3 power=%d screen=%d pm1%s\n", atomic_load(&s_power_ok),
                        atomic_load(&s_screen_ok), s_pm1_report);
    }
    if (now_us < next) return;
    next = now_us + 100000;

    pia_bridge_view(&view.bridge);
    view.seconds = (int)(view.bridge.session_ms / 1000);
    view.bridge.session_ms = 0;   /* redrawn by the second, not the millisecond */
    view.link = link_state(now_us / 1000);
    view.version = "v" BRIDGE_VERSION;
    view.on_board = pico_link_on_board();
    view.swapped = pico_link_swapped();
    if (now_us >= next_slow)
    {
        next_slow = now_us + 1000000;
        /* A flash read, which a session can do without. */
        if (!view.bridge.linked) view.keys = ldn_keys_supports(1) || ldn_keys_supports(3);
        const pia_view_phase_t phase = view.bridge.phase;
        view.rssi = phase == PIA_VIEW_JOINING || phase == PIA_VIEW_JOINED ? ldn_probe_last_rssi() : 0;
        pico_link_stats(&view.rx_frames, &view.tx_frames, NULL, NULL, &view.dropped);
        view.heap_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
        view.lowest_heap_kb = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
    }
    portENTER_CRITICAL(&s_lock);
    s_shared = view;
    s_shared_ready = true;
    portEXIT_CRITICAL(&s_lock);
}
