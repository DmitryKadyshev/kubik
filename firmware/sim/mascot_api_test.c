// Production queue and scheduler with native app/audio/RTOS doubles.
#include "cJSON.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

typedef struct { int active, emotion, action, gaze, progress; float phase; char text[97]; } mascot_overlay_t;
typedef int *SemaphoreHandle_t;
static int mutex, locked, face_locked;
static SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex; }
static void xSemaphoreTake(SemaphoreHandle_t m, int timeout) { (void)timeout; assert(m && !locked); locked = 1; }
static void xSemaphoreGive(SemaphoreHandle_t m) { assert(m && locked); locked = 0; }
#define portMAX_DELAY 1
enum { EMO_COUNT = 14, TALK_IDLE, TALK_HOLD, SS_IDLE, SS_BUSY, MODE_BOOT, MODE_IDLE, MODE_SETUP };
enum { SFX_SETUP_OK, SFX_ERROR, SFX_NOTIFY };
static bool s_setup, s_menu, s_power_off_at, s_act_own, playing, mic, live, standalone;
static int s_power = 1, s_talk = TALK_IDLE, s_srv = SS_IDLE, s_gen = -1;
static int64_t s_last_activity, now = 1000;
static char s_pair_code[17], last_ack[160];
static unsigned ack_count, sound_count;
static uint32_t current_session = 7;
static struct {
    bool mascot_skin, dark;
    struct { float k; } menu;
    int card_n, mode;
    float power_reaction_t;
    struct { bool down; } rub_in;
    mascot_overlay_t mascot_overlay;
} g_face;
static int64_t esp_timer_get_time(void) { return now * 1000; }
static bool power_is_active(int p) { return p == 1; }
static bool audio_stream_playing(void) { return playing; }
static bool audio_mic_is_open(void) { return mic; }
static bool app_voice_live_active(void) { return live; }
static bool standalone_mcp_enabled(void) { return standalone; }
static uint32_t link_session(void) { return current_session; }
static void link_send_json_in_session(const char *json, uint32_t session) {
    assert(!locked && !face_locked && session); ack_count++;
    snprintf(last_ack, sizeof last_ack, "%s", json);
}
static void face_lock(void) { assert(!face_locked); face_locked = 1; }
static void face_unlock(void) { assert(face_locked); face_locked = 0; }
static void wake(bool sound) { (void)sound; assert(!face_locked); }
static void disp_wake(void) { assert(!face_locked && !locked); }
static void audio_sfx(int sound) { (void)sound; assert(!face_locked && !locked); sound_count++; }

static void agent_overlay(mascot_overlay_t *o,bool playing) { (void)o; (void)playing; }
/* PRODUCTION_MASCOT_API */

static char reply[512];
static void command(const char *json, const char *type, uint32_t session) {
    cJSON *j = cJSON_Parse(json); assert(j);
    mascot_api_command(j, type, session, reply, sizeof reply);
    cJSON_Delete(j);
}
static void reset(void) {
    count = 0; memset(jobs, 0, sizeof jobs); memset(&g_face, 0, sizeof g_face);
    g_face.mascot_skin = true; g_face.mode = MODE_IDLE;
    s_setup = s_menu = s_power_off_at = s_act_own = playing = mic = live = false;
    s_power = 1; s_talk = TALK_IDLE; s_srv = SS_IDLE; s_gen = -1;
    s_pair_code[0] = 0; sound_count = ack_count = 0; standalone = true; now += 100000;
}
static void animate(const char *id, uint32_t session) {
    char j[160]; snprintf(j, sizeof j, "{\"id\":\"%s\",\"emotion\":\"happy\",\"duration_ms\":250}", id);
    command(j, "mascot.animate", session);
}
static void queue_and_cancel(void) {
    reset();
    animate("a", 0); assert(strstr(reply, "queued"));
    animate("a", 0); assert(strstr(reply, "duplicate") && count == 1);
    animate("b", 0); animate("c", 0); animate("d", 0); assert(count == 4);
    animate("overflow", 0); assert(strstr(reply, "busy") && count == 4);
    command("{\"id\":\"a\"}", "mascot.cancel", 7); assert(strstr(reply, "not_found"));
    mascot_api_tick(); assert(g_face.mascot_overlay.active && jobs[0].started);
    command("{\"id\":\"a\"}", "mascot.cancel", 0); assert(strstr(reply, "cancel_requested"));
    mascot_api_tick(); assert(count == 3 && !g_face.mascot_overlay.active);
    mascot_api_tick(); assert(g_face.mascot_overlay.active);
    now += 251; mascot_api_tick(); assert(count == 2 && !g_face.mascot_overlay.active);
    assert(ack_count == 0); // Standalone never routes an ACK to a legacy session.
}
static void priorities(void) {
    reset(); animate("held", 0);
    s_menu = true; mascot_api_tick(); assert(count == 1 && !jobs[0].started);
    s_menu = false; s_talk = TALK_HOLD; mascot_api_tick(); assert(!jobs[0].started);
    s_talk = TALK_IDLE; mic = true; mascot_api_tick(); assert(!jobs[0].started);
    mic = false; playing = true; mascot_api_tick(); assert(!jobs[0].started);
    playing = false; s_power = 0; mascot_api_tick(); assert(!jobs[0].started);
    s_power = 1; mascot_api_tick(); assert(jobs[0].started);
    s_srv = SS_BUSY; mascot_api_tick(); assert(count == 0 && !g_face.mascot_overlay.active);
    reset(); command("{\"id\":\"expiry\",\"emotion\":\"happy\",\"ttl_ms\":250}", "mascot.animate", 0);
    s_menu = true; now += 250; mascot_api_tick(); assert(count == 0);
    reset(); command("{\"id\":\"drop\",\"emotion\":\"happy\",\"policy\":\"drop_if_busy\"}", "mascot.animate", 0);
    s_menu = true; mascot_api_tick(); assert(count == 0);
}
static void session_and_sound(void) {
    reset(); animate("legacy", current_session); mascot_api_tick();
    assert(ack_count == 1 && strstr(last_ack, "started"));
    current_session++; mascot_api_tick(); assert(count == 0 && strstr(last_ack, "disconnected"));
    reset(); command("{\"id\":\"sound\",\"sound\":\"notify\"}", "mascot.animate", 0);
    mascot_api_tick(); assert(sound_count == 1); mascot_api_tick(); assert(sound_count == 1);
    reset(); animate("wrong-skin", 0); g_face.mascot_skin = false;
    mascot_api_tick(); assert(!jobs[0].started && !g_face.mascot_overlay.active);
}
int main(void) {
    mascot_api_init(); queue_and_cancel(); priorities(); session_and_sound();
    puts("Mascot scheduler: queue, duplicate/cancel, TTL, voice/menu/power priority and sessions passed");
    return 0;
}
