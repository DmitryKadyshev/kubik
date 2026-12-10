#pragma once
#include <stdint.h>
typedef struct {
    int active, emotion, action, gaze, progress;
    float phase;
    char text[97];
} mascot_overlay_t;
