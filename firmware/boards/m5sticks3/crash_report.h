#pragma once
#include <stdbool.h>
#include <stddef.h>

/* The last crash, kept over the restart that follows it, for the screen and the console.
   crash_report_take() fetches it once; false when there was none. */
#define CRASH_LINES 7
#define CRASH_COLUMNS 30

typedef struct
{
    char screen[CRASH_LINES][CRASH_COLUMNS + 1];
    char console[420];   /* as ESP-IDF words a panic, which the web page knows */
} crash_report_t;

bool crash_report_take(crash_report_t *out);
