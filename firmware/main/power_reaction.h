#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { POWER_REACT_NONE, POWER_REACT_PLUG, POWER_REACT_UNPLUG, POWER_REACT_FULL } power_reaction_t;
typedef struct {
    bool initialized, stable, candidate, candidate_valid, full_seen;
    int64_t since;
    unsigned full_samples;
} power_reaction_state_t;

// Two valid samples at least 500 ms apart; invalid reads never imply unplug.
// A full battery at boot is a baseline, not a new charging event.
static inline power_reaction_t power_reaction_step(power_reaction_state_t *s,
    int64_t now, bool known, bool usb, bool battery, int pct, bool charging) {
    if (!known) { s->candidate_valid=false; s->full_samples=0; return POWER_REACT_NONE; }
    bool full=usb && battery && pct==100 && !charging;
    if (!s->candidate_valid || s->candidate!=usb) {
        s->candidate=usb; s->candidate_valid=true; s->since=now;
        s->full_samples=0;
        return POWER_REACT_NONE;
    }
    if(now-s->since<500) return POWER_REACT_NONE;
    if(!s->initialized) {
        s->initialized=true; s->stable=usb; s->full_seen=full;
        return POWER_REACT_NONE;
    }
    if(s->stable!=usb) {
        s->stable=usb; s->full_seen=false; s->full_samples=0;
        return usb?POWER_REACT_PLUG:POWER_REACT_UNPLUG;
    }
    if(!full) { s->full_samples=0; return POWER_REACT_NONE; }
    if(!s->full_seen && ++s->full_samples>=2) {
        s->full_seen=true; return POWER_REACT_FULL;
    }
    return POWER_REACT_NONE;
}
