#include "stick_ui.h"

#include <stdio.h>
#include <string.h>

#include "stick_font.h"

#define RGB(r, g, b) ((uint16_t)(((r) & 0xf8) << 8 | ((g) & 0xfc) << 3 | (b) >> 3))
#define BLACK RGB(0, 0, 0)
#define WHITE RGB(255, 255, 255)
#define GREY RGB(140, 140, 150)
#define RED RGB(235, 50, 50)
#define GREEN RGB(80, 220, 110)
#define AMBER RGB(255, 180, 40)

/* ---- words ------------------------------------------------------------------ */

/* RFU activities, numbered as in pokefirered's constants/union_room.h. */
static const char *activity_name(uint8_t activity)
{
    if (activity & 0x40) return "Union Room";
    switch (activity & 0x7f)
    {
    case 1: return "Single battle";
    case 2: return "Double battle";
    case 3: return "Multi battle";
    case 4: return "Trade";
    case 9: return "Pokemon Jump";
    case 10: return "Berry Crush";
    case 11: return "Dodrio Berries";
    case 21: return "Wonder Card";
    case 22: return "Wonder News";
    default: return "Linked";
    }
}

/* The font is ASCII, so a Japanese player's name would be a row of question marks. */
static bool readable(const char *name)
{
    if (!*name) return false;
    for (; *name; ++name)
        if (*name < ' ' || *name > '~') return false;
    return true;
}

static void say(stick_status_t *out, stick_tone_t tone, const char *headline, const char *detail)
{
    memset(out, 0, sizeof(*out));   /* the caller compares whole structs */
    out->tone = tone;
    snprintf(out->headline, sizeof(out->headline), "%s", headline);
    snprintf(out->detail, sizeof(out->detail), "%s", detail);
}

void stick_ui_status(const stick_view_t *v, stick_status_t *out)
{
    const pia_bridge_view_t *b = &v->bridge;
    const char *partner = readable(b->partner) ? b->partner : "the Switch";
    char detail[64];

    if (v->starting) { say(out, STICK_TONE_IDLE, "starting", "the radio comes up"); return; }
    /* A live session first: whatever else is odd, it is running. */
    if (b->linked)
    {
        if (b->switches > 1) snprintf(detail, sizeof(detail), "with %d Switches", b->switches);
        else snprintf(detail, sizeof(detail), "with %.24s", partner);
        say(out, STICK_TONE_GOOD, activity_name(b->activity), detail);
        return;
    }
    if (!v->keys) { say(out, STICK_TONE_BAD, "keys needed", "add prod.keys on the web page"); return; }
    if (b->phase == PIA_VIEW_STOPPED) { say(out, STICK_TONE_BUSY, "USB control", "a computer runs the radio"); return; }
    if (b->phase == PIA_VIEW_JOINING)
    {
        snprintf(detail, sizeof(detail), "%.30s", partner);
        say(out, STICK_TONE_BUSY, "joining room", detail);
        return;
    }
    if (b->phase == PIA_VIEW_JOINED)
    {
        say(out, STICK_TONE_BUSY, "room found", "pick the group on the GBA");
        return;
    }
    if (b->phase == PIA_VIEW_HOSTING)
    {
        if (b->activity & 0x40) say(out, STICK_TONE_GOOD, "Union Room", "waiting for the Switch");
        else if (b->switches) say(out, STICK_TONE_BUSY, "Switch joining", "accept it on the GBA");
        else say(out, STICK_TONE_BUSY, "room open", "join it from the Switch");
        return;
    }
    switch (v->link)
    {
    case STICK_LINK_NONE: say(out, STICK_TONE_BAD, "no GB-Link", "check its wires and power"); return;
    case STICK_LINK_WAITING: say(out, STICK_TONE_BUSY, "GB-Link found", "starting its adapter"); return;
    case STICK_LINK_SILENT: say(out, STICK_TONE_BAD, "GB-Link silent", "check its power and wires"); return;
    case STICK_LINK_WRONG_CABLE: say(out, STICK_TONE_BAD, "wrong cable", "use a Game Boy Color cable"); return;
    default: break;
    }
    if (b->phase == PIA_VIEW_SEARCHING && v->link != STICK_LINK_READY)
    {
        say(out, STICK_TONE_BUSY, "searching", "lead a group on the Switch");
        return;
    }
    if (v->link == STICK_LINK_PAGE) { say(out, STICK_TONE_IDLE, "web page linked", "it carries the adapter"); return; }
    if (v->link == STICK_LINK_GBA) { say(out, STICK_TONE_GOOD, "GBA connected", "join or lead a group"); return; }
    say(out, STICK_TONE_GOOD, "radio ready", "start a trade or battle");
}

/* A single lithium cell at rest, in 10% steps; under load it reads a little low. */
int stick_ui_battery_percent(int mv)
{
    static const uint16_t kCell[11] = {3300, 3600, 3680, 3730, 3770, 3800, 3850, 3910, 3980, 4060, 4150};
    if (mv < 2500) return -1;
    if (mv <= kCell[0]) return 0;
    for (int i = 1; i < 11; ++i)
        if (mv < kCell[i]) return (i - 1) * 10 + (mv - kCell[i - 1]) * 10 / (kCell[i] - kCell[i - 1]);
    return 100;
}

/* ---- drawing ---------------------------------------------------------------- */

typedef struct { int width, height, y0, rows; uint16_t *pixels; } band_t;

static band_t band_clear(bool tall, int y0, int rows, uint16_t *pixels)
{
    const band_t b = {.width = tall ? STICK_UI_HEIGHT : STICK_UI_WIDTH, .height = tall ? STICK_UI_WIDTH : STICK_UI_HEIGHT,
                      .y0 = y0, .rows = rows, .pixels = pixels};
    memset(pixels, 0, (size_t)(rows * b.width) * sizeof(*pixels));
    return b;
}

static void put(const band_t *b, int x, int y, uint16_t color)
{
    if (x < 0 || x >= b->width || y < b->y0 || y >= b->y0 + b->rows) return;
    uint8_t *p = (uint8_t *)&b->pixels[(y - b->y0) * b->width + x];
    p[0] = (uint8_t)(color >> 8);
    p[1] = (uint8_t)color;
}

static void fill(const band_t *b, int x, int y, int w, int h, uint16_t color)
{
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) put(b, x + i, y + j, color);
}

static void frame(const band_t *b, int x, int y, int w, int h, uint16_t color)
{
    fill(b, x, y, w, 1, color);
    fill(b, x, y + h - 1, w, 1, color);
    fill(b, x, y, 1, h, color);
    fill(b, x + w - 1, y, 1, h, color);
}

typedef struct { const uint8_t *glyphs; int width, height, scale; } font_t;
static const font_t kTitle = {kFont8x16[0], 8, 16, 2};
static const font_t kLarge = {kFont12x24[0], 12, 24, 1};
static const font_t kSmall = {kFont8x16[0], 8, 16, 1};

static void text(const band_t *b, const font_t *f, int x, int y, uint16_t color, const char *s)
{
    if (y >= b->y0 + b->rows || y + f->height * f->scale <= b->y0) return;
    const int stride = (f->width + 7) / 8;
    for (; *s; ++s, x += f->width * f->scale)
    {
        const unsigned char c = (unsigned char)*s;
        const uint8_t *g = f->glyphs + (c < 32 || c > 126 ? '?' - 32 : c - 32) * f->height * stride;
        for (int row = 0; row < f->height; ++row)
            for (int col = 0; col < f->width; ++col)
                if (g[row * stride + col / 8] & (0x80 >> (col & 7)))
                    fill(b, x + col * f->scale, y + row * f->scale, f->scale, f->scale, color);
    }
}

static int text_width(const font_t *f, const char *s) { return (int)strlen(s) * f->width * f->scale; }

static void centered(const band_t *b, const font_t *f, int y, uint16_t color, const char *s)
{
    text(b, f, (b->width - text_width(f, s)) / 2, y, color, s);
}

/* The ball: red over white, a black band and a button, in 2-pixel blocks to match the type. */
static void ball(const band_t *b, int left, int top)
{
    enum { CELLS = 15 };
    for (int j = 0; j < CELLS; ++j)
        for (int i = 0; i < CELLS; ++i)
        {
            const int dx = i - CELLS / 2, dy = j - CELLS / 2, d = dx * dx + dy * dy;
            if (d > 56) continue;
            uint16_t color = dy < 0 ? RED : WHITE;
            if (dy == 0 || d <= 9) color = BLACK;
            if (d <= 4) color = WHITE;
            fill(b, left + i * 2, top + j * 2, 2, 2, color);
        }
}

static void battery(const band_t *b, const stick_view_t *v, bool tall)
{
    const int percent = stick_ui_battery_percent(v->battery_mv);
    if (percent < 0) return;
    const uint16_t color = v->charging ? GREEN : percent <= 15 ? RED : WHITE;
    const int x = tall ? 6 : 204, y = tall ? 224 : 6;
    frame(b, x, y, 28, 12, WHITE);
    fill(b, x + 28, y + 3, 2, 6, WHITE);
    fill(b, x + 2, y + 2, percent * 24 / 100, 8, color);
    char label[12];
    snprintf(label, sizeof(label), "%d%%", percent);
    if (tall) text(b, &kSmall, x + 34, y - 2, GREY, label);
    else text(b, &kSmall, x + 30 - text_width(&kSmall, label), y + 14, GREY, label);
}

static void header(const band_t *b, const stick_view_t *v)
{
    /* The ball and the title are centered as one; they end 8 pixels short of the battery. */
    static const char title[] = "GB-Link";
    const int left = (STICK_UI_WIDTH - (40 + text_width(&kTitle, title))) / 2;
    ball(b, left, 5);
    text(b, &kTitle, left + 40, 3, WHITE, title);
    battery(b, v, false);
    fill(b, 6, 40, b->width - 12, 2, WHITE);
}

static void signal_bars(const band_t *b, int x, int y, int rssi)
{
    const int bars = rssi >= -50 ? 4 : rssi >= -62 ? 3 : rssi >= -74 ? 2 : 1;
    for (int i = 0; i < 4; ++i)
        fill(b, x + i * 5, y + 9 - i * 3, 3, 3 + i * 3, i < bars ? GREEN : RGB(60, 60, 66));
}

int stick_ui_wrap(const char *s, int columns, int most, char lines[][STICK_UI_LINE])
{
    int count = 0;
    while (*s == ' ') ++s;
    while (*s && count < most)
    {
        int length = (int)strlen(s);
        if (length > columns)
        {
            length = columns;
            while (length > 0 && s[length] != ' ') --length;
            if (length == 0) length = columns;
        }
        snprintf(lines[count++], STICK_UI_LINE, "%.*s", length, s);
        s += length;
        while (*s == ' ') ++s;
    }
    return count;
}

/* The session's time, or the version while there is none. */
static uint16_t bottom_line(const stick_view_t *v, char *line, size_t size)
{
    if (!v->bridge.linked) { snprintf(line, size, "%s", v->version ? v->version : ""); return GREY; }
    if (v->seconds >= 3600) snprintf(line, size, "%d:%02d:%02d", v->seconds / 3600, v->seconds / 60 % 60, v->seconds % 60);
    else snprintf(line, size, "%02d:%02d", v->seconds / 60, v->seconds % 60);
    return WHITE;
}

static const uint16_t kTone[] = {WHITE, GREEN, AMBER, RED};

static void status_page(const band_t *b, const stick_view_t *v)
{
    stick_status_t s;
    stick_ui_status(v, &s);
    header(b, v);
    centered(b, &kLarge, 52, kTone[s.tone], s.headline);
    centered(b, &kSmall, 82, WHITE, s.detail);
    char line[32];
    const uint16_t color = bottom_line(v, line, sizeof(line));
    centered(b, &kSmall, 112, color, line);
    if (v->rssi) signal_bars(b, 212, 114, v->rssi);
}

static void status_page_tall(const band_t *b, const stick_view_t *v)
{
    stick_status_t s;
    stick_ui_status(v, &s);
    ball(b, (b->width - 30) / 2, 8);
    centered(b, &kTitle, 40, WHITE, "GB-Link");
    fill(b, 6, 76, b->width - 12, 2, WHITE);
    char lines[3][STICK_UI_LINE];
    /* One line sits where the middle of two would. */
    int count = stick_ui_wrap(s.headline, b->width / 12, 2, lines);
    for (int i = 0; i < count; ++i) centered(b, &kLarge, 86 + (2 - count) * 12 + i * 24, kTone[s.tone], lines[i]);
    count = stick_ui_wrap(s.detail, b->width / 8, 3, lines);
    for (int i = 0; i < count; ++i) centered(b, &kSmall, 142 + i * 18, WHITE, lines[i]);
    char line[32];
    const uint16_t color = bottom_line(v, line, sizeof(line));
    centered(b, &kSmall, 201, color, line);
    battery(b, v, true);
    if (v->rssi) signal_bars(b, 110, 224, v->rssi);
}

/* A name and its value: side by side, or one above the other when tall. */
static void row(const band_t *b, int index, const char *name, uint16_t color, const char *value)
{
    const bool tall = b->width < STICK_UI_WIDTH;
    const int y = tall ? 1 + index * 34 : 3 + index * 19;
    text(b, &kSmall, tall ? 2 : 6, y, GREY, name);
    text(b, &kSmall, tall ? 2 : 86, tall ? y + 16 : y, color, value);
}

static void details_page(const band_t *b, const stick_view_t *v)
{
    static const char *const kLink[] = {"not found", "starting", "silent", "wrong cable", "ready", "GBA active", "over USB"};
    const bool tall = b->width < STICK_UI_WIDTH;
    char line[40];
    snprintf(line, sizeof(line), "%s%s", kLink[v->link], !v->swapped ? "" : tall ? " swap" : " (swapped)");
    row(b, 0, v->on_board && v->link != STICK_LINK_NONE ? "Adapter" : "GB-Link",
        v->link == STICK_LINK_NONE || v->link == STICK_LINK_SILENT || v->link == STICK_LINK_WRONG_CABLE ? RED : WHITE, line);
    row(b, 1, "Keys", v->keys ? WHITE : RED, v->keys ? "stored" : "missing");
    snprintf(line, sizeof(line), tall ? "%u/%u" : "%u in %u out", (unsigned)v->rx_frames, (unsigned)v->tx_frames);
    row(b, 2, tall ? "Frames in/out" : "Frames", WHITE, line);
    snprintf(line, sizeof(line), "%u frames", (unsigned)v->dropped);
    row(b, 3, "Lost", v->dropped ? AMBER : WHITE, line);
    if (v->rssi) snprintf(line, sizeof(line), "%d dBm", v->rssi);
    else snprintf(line, sizeof(line), "no room heard");
    row(b, 4, "Signal", WHITE, line);
    if (v->battery_mv) snprintf(line, sizeof(line), "%d.%02d V%s", v->battery_mv / 1000, v->battery_mv % 1000 / 10,
                                v->charging ? ", charging" : v->usb ? ", USB" : "");
    else snprintf(line, sizeof(line), "unknown");
    row(b, 5, "Battery", WHITE, line);
    snprintf(line, sizeof(line), "%uK, low %uK", (unsigned)v->heap_kb, (unsigned)v->lowest_heap_kb);
    row(b, 6, "Memory", WHITE, line);
}

void stick_ui_render(const stick_view_t *view, stick_page_t page, bool tall, int y0, int rows, uint16_t *pixels)
{
    const band_t band = band_clear(tall, y0, rows, pixels);
    if (page == STICK_PAGE_DETAILS) details_page(&band, view);
    else if (tall) status_page_tall(&band, view);
    else status_page(&band, view);
}

void stick_ui_render_lines(const char *const *lines, int count, bool tall, int y0, int rows, uint16_t *pixels)
{
    const band_t band = band_clear(tall, y0, rows, pixels);
    for (int i = 0; i < count; ++i) text(&band, &kSmall, 0, 1 + i * 19, i ? WHITE : RED, lines[i]);
}

/* ---- the menu ----------------------------------------------------------------- */

/* The Hat connector's GPIOs. Not G0, which the power chip drives to start the download
   mode. G43 can only send: the chip prints on it as it starts, against a GB-Link's output. */
static const uint8_t kHatPins[] = {1, 2, 3, 4, 5, 6, 7, 8, 43, 44};
#define HAT_PINS (sizeof(kHatPins) / sizeof(kHatPins[0]))
#define SEND_ONLY 43

static bool hat_pin(int pin, bool rx)
{
    if (rx && pin == SEND_ONLY) return false;
    for (size_t i = 0; i < HAT_PINS; ++i)
        if (kHatPins[i] == pin) return true;
    return false;
}

bool stick_menu_valid(int tx, int rx)
{
    if (tx == STICK_GROVE_TX && rx == STICK_GROVE_RX) return true;
    return tx != rx && hat_pin(tx, false) && hat_pin(rx, true);
}

void stick_menu_open(stick_menu_t *m, int rotation, int tx, int rx)
{
    memset(m, 0, sizeof(*m));
    m->rotation = (uint8_t)(rotation & 3);
    m->old_tx = (uint8_t)tx;
    m->old_rx = (uint8_t)rx;
    m->hat = tx != STICK_GROVE_TX;
    m->tx = m->hat ? (uint8_t)tx : 43;
    m->rx = m->hat ? (uint8_t)rx : 44;
}

int stick_menu_tx(const stick_menu_t *m) { return m->hat ? m->tx : STICK_GROVE_TX; }
int stick_menu_rx(const stick_menu_t *m) { return m->hat ? m->rx : STICK_GROVE_RX; }

bool stick_menu_changed(const stick_menu_t *m)
{
    return stick_menu_tx(m) != m->old_tx || stick_menu_rx(m) != m->old_rx;
}

/* The Grove port's pins are fixed, and unchanged wires need no saving. */
static bool row_works(const stick_menu_t *m, int at)
{
    if (at == STICK_MENU_TX || at == STICK_MENU_RX) return m->hat;
    return at != STICK_MENU_SAVE || stick_menu_changed(m);
}

void stick_menu_next(stick_menu_t *m)
{
    do m->row = (m->row + 1) % STICK_MENU_ROWS;
    while (!row_works(m, m->row));
}

static uint8_t next_pin(uint8_t pin, uint8_t other, bool rx)
{
    size_t at = 0;
    while (at < HAT_PINS && kHatPins[at] != pin) ++at;
    do at = (at + 1) % HAT_PINS;
    while (kHatPins[at] == other || !hat_pin(kHatPins[at], rx));
    return kHatPins[at];
}

stick_menu_result_t stick_menu_press(stick_menu_t *m)
{
    switch (m->row)
    {
    case STICK_MENU_ROTATE: m->rotation = (m->rotation + 1) & 3; break;
    case STICK_MENU_PORT: m->hat = !m->hat; break;
    case STICK_MENU_TX: m->tx = next_pin(m->tx, m->rx, false); break;
    case STICK_MENU_RX: m->rx = next_pin(m->rx, m->tx, true); break;
    case STICK_MENU_SAVE: return STICK_MENU_SAVES;
    default: return STICK_MENU_CLOSES;
    }
    return STICK_MENU_STAYS;
}

void stick_ui_render_menu(const stick_menu_t *m, bool tall, int y0, int rows, uint16_t *pixels)
{
    const band_t band = band_clear(tall, y0, rows, pixels);
    const band_t *b = &band;
    const int top = tall ? 26 : 2, step = tall ? 25 : 19, pad = tall ? 4 : 1;
    if (tall)
    {
        text(b, &kSmall, 4, 2, WHITE, "Menu");
        fill(b, 0, 20, b->width, 1, GREY);
    }
    char value[STICK_MENU_ROWS][8] = {{0}};
    snprintf(value[STICK_MENU_ROTATE], sizeof(value[0]), "%d", m->rotation + 1);
    snprintf(value[STICK_MENU_PORT], sizeof(value[0]), "%s", m->hat ? "Hat" : "Grove");
    snprintf(value[STICK_MENU_TX], sizeof(value[0]), "G%d", stick_menu_tx(m));
    snprintf(value[STICK_MENU_RX], sizeof(value[0]), "G%d", stick_menu_rx(m));
    static const char *const kNames[] = {"Rotate", "GB-Link", "To GP9", "To GP8", "Save, restart", "Close"};
    for (int i = 0; i < STICK_MENU_ROWS; ++i)
    {
        const int y = top + i * step;
        const bool works = row_works(m, i);
        if (i == m->row)
        {
            fill(b, 0, y - pad, b->width, 16 + 2 * pad, RGB(40, 60, 110));
            text(b, &kSmall, 4, y, AMBER, ">");
        }
        text(b, &kSmall, 16, y, works ? WHITE : GREY, kNames[i]);
        text(b, &kSmall, tall ? 88 : 104, y, works ? GREEN : GREY, value[i]);
    }
    /* G1 to G4 are also where a GBA can be wired to the board itself. */
    const bool gba = m->hat && (m->tx <= 4 || m->rx <= 4);
    const char *hint = gba ? "G1-G4: no GBA wired to them" : "front: next  side: change";
    if (!tall) { text(b, &kSmall, 4, 118, gba ? AMBER : GREY, hint); return; }
    char lines[3][STICK_UI_LINE];
    const int count = stick_ui_wrap(hint, 16, 3, lines);
    for (int i = 0; i < count; ++i) text(b, &kSmall, 4, 186 + i * 18, gba ? AMBER : GREY, lines[i]);
}
