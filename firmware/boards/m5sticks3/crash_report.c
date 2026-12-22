/* A panic prints its addresses to USB, where nobody may be listening, and restarts. This
   keeps them in RTC memory, which that restart leaves alone. The panic handler is wrapped
   at link time (main/CMakeLists.txt); flash may be out of reach as it runs, so its code is
   in IRAM and it stores numbers only. */
#include "crash_report.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_private/panic_reason.h"
#include "xtensa_context.h"

#define MAGIC 0x47424c43u
#define DEPTH 7
#define CORES 2

typedef struct
{
    uint32_t magic, cause, pseudo, core, address;
    uint32_t pc[CORES][DEPTH], sp[CORES][DEPTH];
    uint32_t check;
} record_t;

static RTC_NOINIT_ATTR record_t s_record;
extern void *g_exc_frames[];
void __real_esp_panic_handler(panic_info_t *info);

static IRAM_ATTR uint32_t checksum(void)
{
    const volatile uint32_t *words = (const volatile uint32_t *)&s_record;
    uint32_t sum = 0x1234567;
    for (size_t i = 0; i < offsetof(record_t, check) / 4; ++i) sum = (sum << 5 | sum >> 27) ^ words[i];
    return sum;
}

void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
    volatile uint32_t *words = (volatile uint32_t *)&s_record;
    for (size_t i = 0; i < sizeof(s_record) / 4; ++i) words[i] = 0;
    const XtExcFrame *own = info->frame;
    s_record.cause = own->exccause;
    s_record.pseudo = info->pseudo_excause;
    s_record.core = (uint32_t)info->core;
    s_record.address = own->excvaddr;
    for (int core = 0; core < CORES; ++core)
    {
        const XtExcFrame *frame = g_exc_frames[core];
        if (!frame) continue;
        esp_backtrace_frame_t at = {.pc = frame->pc, .sp = frame->a1, .next_pc = frame->a0};
        for (int i = 0; i < DEPTH; ++i)
        {
            s_record.pc[core][i] = esp_cpu_process_stack_pc(at.pc);
            s_record.sp[core][i] = at.sp;
            if (!at.next_pc || !esp_backtrace_get_next_frame(&at)) break;
        }
    }
    s_record.magic = MAGIC;
    s_record.check = checksum();
    __real_esp_panic_handler(info);
}

static const char *cause_name(char *space, size_t size)
{
    if (s_record.pseudo && s_record.cause == PANIC_RSN_INTWDT_CPU0) return "Interrupt wdt timeout on CPU0";
    if (s_record.pseudo && s_record.cause == PANIC_RSN_INTWDT_CPU1) return "Interrupt wdt timeout on CPU1";
    if (s_record.pseudo && s_record.cause == PANIC_RSN_CACHEERR) return "Cache error";
    snprintf(space, size, "%s %u at %08x", s_record.pseudo ? "Panic" : "Exception", (unsigned)s_record.cause,
             (unsigned)s_record.address);
    return space;
}

bool crash_report_take(crash_report_t *out)
{
    if (s_record.magic != MAGIC || s_record.check != checksum()) return false;
    memset(out, 0, sizeof(*out));
    char space[40];
    const char *cause = cause_name(space, sizeof(space));
    snprintf(out->screen[0], sizeof(out->screen[0]), "%s", cause);
    size_t at = (size_t)snprintf(out->console, sizeof(out->console),
                                 "Guru Meditation Error: Core  %u panic'ed (%s), before this start\n", (unsigned)s_record.core, cause);
    for (int core = 0; core < CORES; ++core)
    {
        const uint32_t *pc = s_record.pc[core];
        snprintf(out->screen[1 + 2 * core], CRASH_COLUMNS + 1, "%d %08x %08x %08x", core, (unsigned)pc[0],
                 (unsigned)pc[1], (unsigned)pc[2]);
        snprintf(out->screen[2 + 2 * core], CRASH_COLUMNS + 1, "  %08x %08x %08x", (unsigned)pc[3], (unsigned)pc[4],
                 (unsigned)pc[5]);
        at += (size_t)snprintf(out->console + at, sizeof(out->console) - at, "Backtrace:");
        for (int i = 0; i < DEPTH && pc[i]; ++i)
            at += (size_t)snprintf(out->console + at, sizeof(out->console) - at, " 0x%08x:0x%08x", (unsigned)pc[i],
                                   (unsigned)s_record.sp[core][i]);
        at += (size_t)snprintf(out->console + at, sizeof(out->console) - at, "\n");
    }
    snprintf(out->screen[5], sizeof(out->screen[5]), "build %.20s", esp_app_get_description()->version);
    snprintf(out->screen[6], sizeof(out->screen[6]), "photo this, then press a key");
    s_record.magic = 0;
    return true;
}
