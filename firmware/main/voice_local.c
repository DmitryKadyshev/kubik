#include "agent_io.h"
#include "voice_local.h"
#include "app_internal.h"
#include "standalone_mcp.h"
#include "device_api.h"
#include "audio.h"
#include "ima_adpcm.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

enum { IDLE, CONFIG, PREPARED, RECORD, STT, TTS, FINISHED };
static atomic_int state;
static atomic_bool cancel, complete, failed;
static int64_t started;
static char phrase[481], result[321];
static const char *failure;
static portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
static char last[321];
static const char *phase = "idle";
static unsigned revision;
static voice_diag_t pending_diag, last_diag;
static uint8_t *blocks[10];
static int frames, voiced, quiet;
static ima_state_t encoder;
static int16_t downsampled[320];

static bool claim(int desired) {
    int idle = IDLE;
    return atomic_compare_exchange_strong(&state,&idle,desired);
}
bool voice_claim_config(void) { return claim(CONFIG); }
void voice_release_config(void) { state = IDLE; }
bool voice_busy(void) { return state != IDLE; }
bool voice_recording(void) { return state == RECORD; }
bool voice_transcribing(void) { return state == STT; }
bool voice_cancelled(void) { return cancel || !standalone_mcp_listening(); }
int capture_frames(void) { return frames; }

static void publish(const char *name,const char *text) {
    portENTER_CRITICAL(&status_lock);
    if (state==FINISHED) last_diag=pending_diag;
    else last_diag=(voice_diag_t){0};
    phase = name;
    revision++;
    if (text) memcpy(last,text,sizeof last);
    portEXIT_CRITICAL(&status_lock);
    push_event(name,0);
}

static bool add_storage(cJSON *v,const voice_diag_t *d) {
    if (!d->tts) return true;
    return cJSON_AddStringToObject(v,"storage",d->sd?"sd":"ram") &&
        cJSON_AddStringToObject(v,"playback_mode",d->sd?"preload":"adaptive") &&
        cJSON_AddNumberToObject(v,"download_ms",d->download_ms) &&
        cJSON_AddNumberToObject(v,"file_bytes",d->file_bytes) &&
        cJSON_AddNumberToObject(v,"playback_start_ms",d->playback_start_ms) &&
        (!d->fallback || cJSON_AddStringToObject(v,"fallback",d->fallback));
}

static bool add_diagnostics(cJSON *j,const voice_diag_t *d) {
    if (!d->stage) return true;
    cJSON *v=cJSON_AddObjectToObject(j,"diag");
    return v && add_storage(v,d) && cJSON_AddStringToObject(v,"stage",d->stage) &&
        cJSON_AddNumberToObject(v,"http",d->http) && cJSON_AddNumberToObject(v,"tls",d->tls) &&
        cJSON_AddNumberToObject(v,"errno",d->socket_error) && cJSON_AddNumberToObject(v,"first_ms",d->first_ms) &&
        cJSON_AddNumberToObject(v,"window_ms",d->window_ms) && cJSON_AddNumberToObject(v,"played_ms",d->played_ms) &&
        cJSON_AddNumberToObject(v,"gaps",d->gaps) && cJSON_AddNumberToObject(v,"gap_ms",d->gap_ms) &&
        cJSON_AddNumberToObject(v,"total_ms",d->total_ms);
}

void voice_status(char *out,size_t cap) {
    char text[sizeof last];
    portENTER_CRITICAL(&status_lock);
    memcpy(text,last,sizeof text);
    const char *name = phase;
    unsigned seq = revision;
    int engine = atomic_load(&state);
    voice_diag_t diag=last_diag;
    portEXIT_CRITICAL(&status_lock);
    static const char *const engines[] = {"idle","config","prepared","record","stt","tts","finished"};
    cJSON *j = cJSON_CreateObject();
    if (!j || !cJSON_AddStringToObject(j,"state",name) || !cJSON_AddNumberToObject(j,"revision",seq) ||
        !cJSON_AddBoolToObject(j,"busy",engine!=IDLE) ||
        !cJSON_AddStringToObject(j,"engine_state",engines[engine]) ||
        !cJSON_AddStringToObject(j,"transcript",text) || !add_diagnostics(j,&diag) || !cJSON_PrintPreallocated(j,out,cap,false))
        snprintf(out,cap,"{\"state\":\"unavailable\"}");
    cJSON_Delete(j);
}

static void release_capture(void) {
    for (unsigned i=0;i<10;i++) { free(blocks[i]); blocks[i]=NULL; }
}

// Store independent 40 ms frames at 8 kHz, 4-bit IMA. Expand to PCM WAV on upload.
static uint8_t *slot(int frame) { return blocks[frame/20] + (frame%20)*163; }
void capture_decode(int frame,int16_t *pcm) {
    ima_state_t decoder;
    ima_read_header(slot(frame),&decoder);
    ima_decode(&decoder,slot(frame)+3,160,pcm);
}

static void record(const int16_t *pcm,int n,const uint8_t *ima) {
    (void)ima;
    if (complete) return;
    if (!pcm || n!=960) { failed=true; complete=true; return; }
    if (frames%20==0) blocks[frames/20]=malloc(20*163);
    if (!blocks[frames/20]) { failed=true; complete=true; return; }
    int energy=0;
    for (int i=0;i<320;i++) {
        downsampled[i]=(pcm[3*i]+pcm[3*i+1]+pcm[3*i+2])/3;
        energy+=abs(downsampled[i]);
    }
    ima_encode(&encoder,downsampled,320,slot(frames++));
    if (energy>320*300) { voiced++; quiet=0; } else quiet++;
    if (frames==200 || (voiced>=4 && quiet>=20)) complete=true;
}

static void worker(void *unused) {
    (void)unused;
    result[0]=0;
    failure=voice_request(state==TTS ? phrase : NULL,result,sizeof result,&pending_diag);
    release_capture();
    state=FINISHED;
    vTaskDelete(NULL);
}

static bool start(int operation) {
    state=operation;
    publish(operation==TTS ? "speaking" : "transcribing",NULL);
    if (xTaskCreate(worker,"voice_http",8192,NULL,5,NULL)==pdPASS) return true;
    release_capture();
    agent_speech_done();
    publish("memory_error",NULL);
    state=IDLE;
    return false;
}

static bool available(void) {
    return standalone_mcp_listening() && !s_menu && !s_setup && !s_power_off_at && power_is_active(s_power);
}

bool voice_prepare(const char *text) {
    if (!standalone_mcp_listening() || s_menu || s_setup || s_power_off_at || s_power==PWR_DARK_MANUAL) return false;
    if (g_settings.volume<20 || device_speech_busy() || !claim(CONFIG)) return false;
    if (!voice_config()->tts.base[0]) { state=IDLE; return false; }
    cancel=false;
    strcpy(phrase,text);
    return true;
}

void voice_commit(void) {
    // Publish before handing ownership to the app task, which may immediately
    // start the worker. The previous operation's result is no longer current.
    publish("queued",NULL);
    state=PREPARED;
}

bool voice_say(const char *text) {
    if (!available() || !voice_prepare(text)) return false;
    voice_commit();
    return true;
}

static void begin_speech(void) {
    if (!cancel && !s_menu && !s_setup && s_power!=PWR_DARK_MANUAL && !s_power_off_at)
        power_fire(PE_WAKE,false);
    if (cancel || !available()) {
        agent_speech_done();
        publish("cancelled",NULL);
        state=IDLE;
        return;
    }
    face_lock();
    face_card(&g_face,NULL);
    face_unlock();
    start(TTS);
}

bool voice_finish(void) {
    if (!voice_recording()) return false;
    audio_mic_gate(false,NULL);
    if (cancel || failed || frames<3) {
        release_capture();
        publish(cancel ? "cancelled" : "capture_error",NULL);
        state=IDLE;
    } else start(STT);
    return true;
}

bool voice_key(bool down) {
    if (voice_recording()) {
        if (down || now_ms()-started>=LATCH_MS) voice_finish();
        return true;
    }
    if (!down) return false;
    if (voice_busy()) { cancel=true; return true; }
    if (!available() || device_speech_busy() || !claim(RECORD)) return false;
    if (!voice_config()->stt.base[0]) { state=IDLE; return false; }
    if (agent_full()) {
        publish("queue_full",NULL);
        bubble_raw(BUB_ERROR,"Voice inbox full",3.f);
        state=IDLE;
        return true;
    }
    cancel=false; complete=false; failed=false;
    frames=voiced=quiet=0;
    encoder=(ima_state_t){0};
    started=now_ms();
    if (!audio_mic_gate(true,record)) { failed=true; voice_finish(); return true; }
    publish("recording",NULL);
    disp_wake();
    return true;
}

static void finish_result(void) {
    agent_speech_done();
    if (cancel) publish("cancelled",NULL);
    else if (failure) {
        publish(failure,NULL);
        bubble_raw(BUB_ERROR,"Voice request failed",3.f);
    } else if (result[0]) {
        agent_input(result,voice_config()->language);
        publish("transcript",result);
        face_lock(); face_card(&g_face,result); face_unlock();
        disp_wake();
    } else publish("played",NULL);
    state=IDLE;
}

void voice_tick(void) {
    int current=state;
    if (current==IDLE || current==CONFIG) return;
    if (current==PREPARED) { begin_speech(); return; }
    if (!available()) cancel=true;
    if (current==FINISHED) { finish_result(); return; }
    s_last_activity=now_ms();
    if (current==RECORD && (cancel || complete || now_ms()-started>=8500)) voice_finish();
}
