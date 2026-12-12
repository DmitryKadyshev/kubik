// Exercise the real local voice state machine with a manually scheduled worker.
#include "voice_local.h"
#include "ima_adpcm.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) assert(!(*(m))++)
#define portEXIT_CRITICAL(m) assert(--(*(m))==0)
enum { PWR_AWAKE, PWR_DARK_MANUAL, PE_WAKE, BUB_ERROR, LATCH_MS=500, pdPASS=1 };
static int s_power, g_face;
static bool s_menu, s_setup;
static int64_t s_power_off_at, s_last_activity;
static struct { int volume; } g_settings={100};
static bool listening=true, task_fail;
static void (*pending_worker)(void *);
static const char *worker_error;
static const char *last_event;
static int64_t now_ms(void) { return 100; }
static bool standalone_mcp_listening(void) { return listening; }
static bool power_is_active(int power) { return power==PWR_AWAKE; }
static void power_fire(int event,bool sound) { (void)event; (void)sound; }
static void face_lock(void) {}
static void face_unlock(void) {}
static void face_card(void *face,const char *text) { (void)face; (void)text; }
static void disp_wake(void) {}
static void bubble_raw(int icon,const char *text,float seconds) { (void)icon; (void)text; (void)seconds; }
static void agent_speech_done(void) {}
static bool agent_full(void) { return false; }
static void agent_input(const char *text,const char *language) { (void)text; (void)language; }
static bool audio_mic_gate(bool enabled,void (*callback)(const int16_t *,int,const uint8_t *)) {
    (void)enabled; (void)callback; return true;
}
bool device_speech_busy(void) { return false; }
void push_event(const char *type,unsigned seq) { (void)seq; last_event=type; }
const voice_config_t *voice_config(void) {
    static const voice_config_t config={.tts.base="https://test"};
    return &config;
}
const char *voice_request(const char *text,char *out,size_t cap,voice_diag_t *diag) {
    assert(text && *text && cap);
    out[0]=0;
    *diag=(voice_diag_t){.stage=worker_error?"deadline":"done",.tts=true,
                        .socket_error=worker_error?113:0,.played_ms=worker_error?0:40};
    return worker_error;
}
static int task_create(void (*fn)(void *)) {
    if (task_fail) return 0;
    assert(!pending_worker);
    pending_worker=fn;
    return pdPASS;
}
#define xTaskCreate(fn,name,stack,arg,priority,handle) task_create(fn)
#define vTaskDelete(p) ((void)(p))

/* PRODUCTION_VOICE_LOCAL */

static void check(const char *phase_name,const char *engine_name,bool busy_expected) {
    char out[1152];
    voice_status(out,sizeof out);
    cJSON *j=cJSON_Parse(out);
    assert(j);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"state")),phase_name));
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"engine_state")),engine_name));
    cJSON *b=cJSON_GetObjectItemCaseSensitive(j,"busy");
    assert(cJSON_IsBool(b) && cJSON_IsTrue(b)==busy_expected && voice_busy()==busy_expected);
    cJSON_Delete(j);
}

static void run_worker(void) {
    assert(pending_worker);
    void (*fn)(void *)=pending_worker;
    pending_worker=NULL;
    fn(NULL);
}

static void network_then_success(void) {
    worker_error="network_error";
    assert(voice_say("Test"));
    check("queued","prepared",true);
    assert(!strcmp(last_event,"queued") && !voice_say("Busy"));
    voice_tick();
    check("speaking","tts",true);
    run_worker();
    check("speaking","finished",true);
    voice_tick();
    check("network_error","idle",false);
    char out[1152];
    voice_status(out,sizeof out);
    assert(strstr(out,"\"errno\":113") && strstr(out,"\"stage\":\"deadline\""));
    worker_error=NULL;
    assert(voice_say("Retry"));
    check("queued","prepared",true);
    voice_status(out,sizeof out);
    assert(!strstr(out,"\"diag\""));
    voice_tick();
    run_worker();
    voice_tick();
    check("played","idle",false);
}

static void failures(void) {
    task_fail=true;
    assert(voice_say("No memory"));
    voice_tick();
    check("memory_error","idle",false);
    task_fail=false;
    assert(voice_say("Disconnect"));
    voice_tick();
    listening=false;
    voice_tick();
    run_worker();
    voice_tick();
    check("cancelled","idle",false);
    listening=true;
    assert(voice_say("Again"));
    voice_tick();
    run_worker();
    voice_tick();
    check("played","idle",false);
}

int main(void) {
    check("idle","idle",false);
    assert(voice_claim_config());
    check("idle","config",true);
    voice_release_config();
    network_then_success();
    failures();
    puts("Voice: queued, busy, network error, cancellation, allocation failure and retry passed");
}
