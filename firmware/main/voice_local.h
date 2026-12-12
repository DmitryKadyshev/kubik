#pragma once
#include "cJSON.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char base[129], model[65], key[257];
} provider_t;
typedef struct {
    provider_t stt, tts;
    char language[3], voice[49];
    int speed;
} voice_config_t;

void voice_load(void);
bool voice_save(const cJSON *args);
char *voice_public_config(void);
const voice_config_t *voice_config(void);
bool voice_busy(void);
bool voice_recording(void);
bool voice_transcribing(void);
bool voice_key(bool down);
bool voice_finish(void);
void voice_tick(void);
bool voice_say(const char *text);
void voice_status(char *out, size_t cap);
bool voice_cancelled(void);
typedef struct {
    const char *stage, *fallback;
    bool tts, sd;
    uint32_t file_bytes, download_ms, playback_start_ms;
    int http, tls, socket_error;
    uint32_t first_ms, window_ms, played_ms, gaps, gap_ms, total_ms;
} voice_diag_t;
const char *voice_request(const char *text, char *transcript, size_t cap, voice_diag_t *diag);
int capture_frames(void);
void capture_decode(int frame, int16_t *pcm);
void push_event(const char *type, unsigned seq);
bool voice_claim_config(void);
void voice_release_config(void);
bool device_speech_busy(void);
bool voice_prepare(const char *text);
void voice_commit(void);
