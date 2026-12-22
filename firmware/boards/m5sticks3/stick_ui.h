#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pia_bridge.h"

/* What the StickS3's screen shows, with no hardware in it: a view of the board goes in,
   pixels come out. tools/stick_ui_test.c builds it on a PC. */

#define STICK_UI_WIDTH 240
#define STICK_UI_HEIGHT 135

typedef enum
{
    STICK_LINK_NONE,        /* nothing on the Grove port, and no GBA on the board's own pins */
    STICK_LINK_WAITING,     /* a GB-Link is there but its adapter has not started */
    STICK_LINK_SILENT,      /* the same, for longer than starting takes */
    STICK_LINK_WRONG_CABLE, /* the GB-Link sees a cable that does not work */
    STICK_LINK_READY,       /* the adapter waits for the GBA */
    STICK_LINK_GBA,         /* a GBA is using the adapter */
    STICK_LINK_PAGE,        /* the web page carries the adapter over USB */
} stick_link_t;

typedef struct
{
    bool starting;          /* the bridge does not run yet; nothing else is known */
    pia_bridge_view_t bridge;
    stick_link_t link;
    const char *version;
    bool on_board;          /* the adapter is this board's own, not a GB-Link's */
    bool swapped;           /* LDN_PICO_SWAP is in effect */
    bool keys;
    int seconds;            /* the session's length */
    int rssi;               /* the Switch's signal in dBm, 0 unknown */
    int battery_mv;         /* 0 unknown */
    bool usb;               /* powered from USB */
    bool charging;
    uint32_t rx_frames, tx_frames, dropped;
    uint32_t heap_kb, lowest_heap_kb;
} stick_view_t;

typedef enum { STICK_PAGE_STATUS, STICK_PAGE_DETAILS, STICK_PAGE_COUNT } stick_page_t;

typedef enum { STICK_TONE_IDLE, STICK_TONE_GOOD, STICK_TONE_BUSY, STICK_TONE_BAD } stick_tone_t;

/* The status page's words: a headline of at most 20 characters and a line of at most 30. */
typedef struct
{
    char headline[21];
    char detail[31];
    stick_tone_t tone;
} stick_status_t;

void stick_ui_status(const stick_view_t *view, stick_status_t *out);

/* Rough charge of the cell from its voltage, 0 to 100; -1 unknown. */
int stick_ui_battery_percent(int millivolts);

/* Draw rows y0 to y0 + rows - 1 of the page into `pixels`, STICK_UI_WIDTH wide, RGB565 with
   the high byte first as the panel takes it. The screen is drawn a band at a time, so it
   needs no full frame in memory. */
void stick_ui_render(const stick_view_t *view, stick_page_t page, int y0, int rows, uint16_t *pixels);

/* The menu for the GB-Link's two wires: the Grove port, or any two of the Hat connector's. */
typedef enum { STICK_MENU_PORT, STICK_MENU_TX, STICK_MENU_RX, STICK_MENU_SAVE, STICK_MENU_CANCEL, STICK_MENU_ROWS } stick_menu_row_t;
typedef enum { STICK_MENU_STAYS, STICK_MENU_SAVES, STICK_MENU_CLOSES } stick_menu_result_t;

typedef struct
{
    bool hat;
    uint8_t tx, rx;         /* the Hat's GPIOs, kept while the Grove port is chosen */
    uint8_t row;
} stick_menu_t;

#define STICK_GROVE_TX 9
#define STICK_GROVE_RX 10

/* Opens on the pins in use; the Hat's come up as 43 and 44 the first time. */
void stick_menu_open(stick_menu_t *menu, int tx, int rx);
void stick_menu_next(stick_menu_t *menu);
stick_menu_result_t stick_menu_press(stick_menu_t *menu);
int stick_menu_tx(const stick_menu_t *menu);
int stick_menu_rx(const stick_menu_t *menu);
/* Whether these two can be used together: the Grove port's own, or two different Hat pins. */
bool stick_menu_valid(int tx, int rx);
void stick_ui_render_menu(const stick_menu_t *menu, int y0, int rows, uint16_t *pixels);

/* The same for up to seven plain lines of 30 characters: the last crash. */
void stick_ui_render_lines(const char *const *lines, int count, int y0, int rows, uint16_t *pixels);
