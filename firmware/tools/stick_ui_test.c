/* The StickS3's screen on a PC: checks the words for every state and draws the pages. Build
   and run from firmware/:

       cc -std=c11 -Wall -Wextra -I common -I boards/m5sticks3 tools/stick_ui_test.c \
          boards/m5sticks3/stick_ui.c -o /tmp/stick_ui_test && /tmp/stick_ui_test [directory]

   With a directory, each screen is also written there as a .ppm picture. */
#include "stick_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIXELS (STICK_UI_WIDTH * STICK_UI_HEIGHT)
static int s_failed, s_checks;

static void check(int ok, const char *what)
{
    ++s_checks;
    if (!ok) { ++s_failed; printf("FAILED: %s\n", what); }
}

static void screen(const char *directory, const char *name, const stick_view_t *v, stick_page_t page, const char *headline)
{
    static uint16_t whole[PIXELS], bands[PIXELS + 15 * STICK_UI_WIDTH];
    stick_status_t s;
    char what[96];
    stick_ui_status(v, &s);
    snprintf(what, sizeof(what), "%s says \"%s\", not \"%s\"", name, headline, s.headline);
    check(!strcmp(s.headline, headline), what);
    snprintf(what, sizeof(what), "%s has a detail line", name);
    check(s.detail[0] != 0, what);
    snprintf(what, sizeof(what), "%s: \"%s\" is short enough not to be cut", name, s.detail);
    check(strlen(s.detail) < sizeof(s.detail) - 1 && strlen(s.headline) < sizeof(s.headline) - 1, what);

    /* The band the board draws must add up to the same picture, and stay inside its buffer. */
    stick_ui_render(v, page, 0, STICK_UI_HEIGHT, whole);
    for (int y = 0; y < STICK_UI_HEIGHT; y += 15)
    {
        uint16_t *band = bands + y * STICK_UI_WIDTH;
        memset(band + 15 * STICK_UI_WIDTH, 0xa5, 15 * STICK_UI_WIDTH * sizeof(*band));
        stick_ui_render(v, page, y, 15, band);
        for (int i = 0; i < 15 * STICK_UI_WIDTH; ++i)
            if (band[15 * STICK_UI_WIDTH + i] != 0xa5a5) { check(0, "a band stays in its buffer"); break; }
    }
    snprintf(what, sizeof(what), "%s drawn in bands is the same picture", name);
    check(!memcmp(whole, bands, sizeof(whole)), what);
    if (!directory) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", directory, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6 %d %d 255\n", STICK_UI_WIDTH, STICK_UI_HEIGHT);
    for (int i = 0; i < PIXELS; ++i)
    {
        const uint8_t *p = (const uint8_t *)&whole[i];
        const unsigned c = (unsigned)p[0] << 8 | p[1];
        const uint8_t rgb[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)((c >> 5 & 63) * 255 / 63),
                                (uint8_t)((c & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void menu(const char *directory, const char *name, const stick_menu_t *m)
{
    if (!directory) return;
    static uint16_t pixels[PIXELS];
    stick_ui_render_menu(m, 0, STICK_UI_HEIGHT, pixels);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", directory, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6 %d %d 255\n", STICK_UI_WIDTH, STICK_UI_HEIGHT);
    for (int i = 0; i < PIXELS; ++i)
    {
        const uint8_t *p = (const uint8_t *)&pixels[i];
        const unsigned c = (unsigned)p[0] << 8 | p[1];
        const uint8_t rgb[3] = {(uint8_t)(c >> 11 << 3), (uint8_t)((c >> 5 & 63) << 2), (uint8_t)((c & 31) << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : NULL;
    const stick_view_t base = {.version = "v2.2.4", .bridge.phase = PIA_VIEW_IDLE, .link = STICK_LINK_READY, .keys = true,
                               .battery_mv = 3950, .rx_frames = 1204, .tx_frames = 1187, .heap_kb = 104, .lowest_heap_kb = 88};
    stick_view_t v = base;
    screen(dir, "ready", &v, STICK_PAGE_STATUS, "radio ready");
    screen(dir, "details", &v, STICK_PAGE_DETAILS, "radio ready");
    v.bridge.phase = PIA_VIEW_SEARCHING;   /* adapter firmware without search reports */
    screen(dir, "ready-old-adapter", &v, STICK_PAGE_STATUS, "radio ready");
    v.link = STICK_LINK_GBA;
    screen(dir, "searching", &v, STICK_PAGE_STATUS, "searching");
    v.bridge.phase = PIA_VIEW_IDLE;
    screen(dir, "gba", &v, STICK_PAGE_STATUS, "GBA connected");

    v = base; v.keys = false; v.usb = v.charging = true;
    screen(dir, "keys", &v, STICK_PAGE_STATUS, "keys needed");
    v = base; v.bridge.phase = PIA_VIEW_STOPPED;
    screen(dir, "stopped", &v, STICK_PAGE_STATUS, "USB control");
    v = base; v.link = STICK_LINK_NONE; v.on_board = true;
    screen(dir, "no-gblink", &v, STICK_PAGE_STATUS, "no GB-Link");
    v.link = STICK_LINK_WAITING;
    screen(dir, "waiting", &v, STICK_PAGE_STATUS, "GB-Link found");
    v.link = STICK_LINK_SILENT;
    screen(dir, "silent", &v, STICK_PAGE_STATUS, "GB-Link silent");
    v.link = STICK_LINK_WRONG_CABLE;
    screen(dir, "wrong-cable", &v, STICK_PAGE_STATUS, "wrong cable");
    v.link = STICK_LINK_PAGE;
    screen(dir, "page", &v, STICK_PAGE_STATUS, "web page linked");

    v = base; v.link = STICK_LINK_GBA; v.bridge.phase = PIA_VIEW_JOINING; v.bridge.switches = 1;
    strcpy(v.bridge.partner, "RED"); v.rssi = -52;
    screen(dir, "joining", &v, STICK_PAGE_STATUS, "joining room");
    v.bridge.phase = PIA_VIEW_JOINED;
    screen(dir, "joined", &v, STICK_PAGE_STATUS, "room found");
    v.bridge.linked = true; v.bridge.activity = 4; v.seconds = 194;
    screen(dir, "trade", &v, STICK_PAGE_STATUS, "Trade");
    v.link = STICK_LINK_SILENT;            /* a running session wins over a hiccup */
    v.bridge.activity = 0x40;
    screen(dir, "union-linked", &v, STICK_PAGE_STATUS, "Union Room");
    /* A Japanese name, which the font does not have. */
    memset(v.bridge.partner, 0xe3, 32); v.seconds = 3 * 3600 + 25; v.battery_mv = 3400;
    screen(dir, "japanese-name", &v, STICK_PAGE_STATUS, "Union Room");
    stick_status_t s;
    stick_ui_status(&v, &s);
    check(!strcmp(s.detail, "with the Switch"), "a name outside ASCII is left out");

    v = base; v.link = STICK_LINK_GBA; v.bridge.phase = PIA_VIEW_HOSTING; v.bridge.activity = 3;
    screen(dir, "hosting", &v, STICK_PAGE_STATUS, "room open");
    v.bridge.switches = 1;
    screen(dir, "hosting-joining", &v, STICK_PAGE_STATUS, "Switch joining");
    v.bridge.switches = 3; v.bridge.linked = true; v.seconds = 61;
    screen(dir, "multi", &v, STICK_PAGE_STATUS, "Multi battle");

    check(stick_ui_battery_percent(0) == -1 && stick_ui_battery_percent(3000) == 0 &&
          stick_ui_battery_percent(4200) == 100, "battery ends");
    int last = 0, rising = 1;
    for (int mv = 3000; mv < 4300; ++mv)
    {
        const int p = stick_ui_battery_percent(mv);
        rising &= p >= last && p <= 100;
        last = p;
    }
    check(rising, "battery percent rises with voltage");
    /* The wires menu, by button presses. */
    stick_menu_t m;
    stick_menu_open(&m, 9, 10);
    check(!m.hat && stick_menu_tx(&m) == 9 && stick_menu_rx(&m) == 10, "the menu opens on the Grove port");
    menu(dir, "menu-grove", &m);
    stick_menu_next(&m);
    check(m.row == STICK_MENU_SAVE, "the Grove port's pins are not for choosing");
    stick_menu_next(&m); stick_menu_next(&m);
    check(m.row == STICK_MENU_PORT && stick_menu_press(&m) == STICK_MENU_STAYS && m.hat, "the port changes to the Hat");
    check(stick_menu_tx(&m) == 43 && stick_menu_rx(&m) == 44, "which starts on G43 and G44");
    menu(dir, "menu-hat", &m);
    bool seen[45][45] = {{false}};
    int pairs = 0, wrong = 0;
    for (int i = 0; i < 10; ++i)
    {
        m.row = STICK_MENU_TX; stick_menu_press(&m);
        m.row = STICK_MENU_RX;
        for (int j = 0; j < 10; ++j)
        {
            stick_menu_press(&m);
            const int tx = stick_menu_tx(&m), rx = stick_menu_rx(&m);
            wrong += !stick_menu_valid(tx, rx);
            if (!seen[tx][rx]) { seen[tx][rx] = true; ++pairs; }
        }
    }
    check(wrong == 0, "the menu only offers pairs that can be used");
    check(pairs >= 72, "and nearly all of them come round");
    int valid = 0;
    for (int tx = 0; tx < 256; ++tx) for (int rx = 0; rx < 256; ++rx) valid += stick_menu_valid(tx, rx);
    check(valid == 10 * 9 - 9 + 1, "every pair of Hat pins but those receiving on G43, and the Grove port");
    check(!stick_menu_valid(0, 0) && !stick_menu_valid(9, 9) && !stick_menu_valid(39, 40), "not the screen's, nor one twice");
    stick_menu_open(&m, 2, 6);
    check(m.hat && m.tx == 2 && m.rx == 6, "it opens on the Hat pins in use");
    m.row = STICK_MENU_RX;
    menu(dir, "menu-g2", &m);
    stick_menu_next(&m);
    check(stick_menu_press(&m) == STICK_MENU_SAVES, "save");
    stick_menu_next(&m);
    check(stick_menu_press(&m) == STICK_MENU_CLOSES, "cancel");
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed != 0;
}
