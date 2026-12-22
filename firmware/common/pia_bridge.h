#pragma once
#include "ldn_keys.h"

/* Standalone bridge: finds the Switch's room, joins it, and relays between the
   GB-Link adapter and the Pia session entirely on-device. */

void pia_bridge_start(void);
void pia_bridge_stop(void);
bool pia_bridge_running(void);
/* Joined to a room and relaying. */
bool pia_bridge_in_session(void);
void pia_bridge_poll(void);
void pia_bridge_room(const ldn_network_t *net);
void pia_bridge_status(char *out, size_t cap);

/* What the bridge is doing, for a board with a screen. Call from the bridge's task. */
typedef enum
{
    PIA_VIEW_STOPPED,       /* a USB host runs the radio itself */
    PIA_VIEW_IDLE,          /* waiting for the adapter, or for the GBA to look for a group */
    PIA_VIEW_SEARCHING,     /* looking for a Switch's room */
    PIA_VIEW_JOINING,
    PIA_VIEW_JOINED,        /* in the room, the GBA not in its group yet */
    PIA_VIEW_HOSTING,       /* the GBA leads and the board hosts its room */
} pia_view_phase_t;

typedef struct
{
    pia_view_phase_t phase;
    bool linked;            /* the GBA and at least one Switch are in the same group */
    uint8_t activity;       /* as in kGroupActivity; bit 6 the Union Room; 0 unknown */
    uint8_t switches;       /* Switches in the room */
    char partner[33];       /* the first Switch's name, empty when unknown */
    int64_t session_ms;     /* since the two were linked, 0 while they are not */
} pia_bridge_view_t;

void pia_bridge_view(pia_bridge_view_t *out);
