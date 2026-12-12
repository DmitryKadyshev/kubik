#include "voice_local.h"
#include "device_api.h"
#include "app_internal.h"
#include "standalone_mcp.h"
#include "audio.h"
#include "ima_adpcm.h"
#include "mbedtls/base64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// One continuous IMA sequence. Each packet represents 100 ms of speech.
// The HTTP task owns writes. The app task only checks expiry and local overrides.
static atomic_flag busy = ATOMIC_FLAG_INIT;
static char stream_id[33];
static int next;
static int64_t deadline;
static bool ending;

bool device_speech_busy(void) {
    if (atomic_flag_test_and_set(&busy)) return true;
    bool active = *stream_id != 0;
    atomic_flag_clear(&busy);
    return active;
}

static bool available(void) {
    return !voice_busy() && standalone_mcp_listening() && !s_setup && !s_menu && power_is_active(s_power) &&
           !s_power_off_at && g_settings.volume >= 20 && !audio_mic_is_open();
}

static void stop(void) {
    audio_stream_stop();
    stream_id[0] = 0;
}

void device_speech_tick(void) {
    if (atomic_flag_test_and_set(&busy)) return;
    if (*stream_id) {
        if (ending && audio_stream_drained()) stop();
        else if (!available() || now_ms() >= deadline) stop();
        else s_last_activity = now_ms();
    }
    atomic_flag_clear(&busy);
}

static const char *check_packet(const char *id, int seq) {
    if (!available()) return "speech unavailable";
    if (*stream_id && (strcmp(id,stream_id) || ending)) return "busy";
    if (seq != (*stream_id ? next : 0)) return "unexpected sequence";
    if (seq && 100u * seq > audio_stream_played_ms() + 700) return "retry";
    return NULL;
}

static const char *push(const char *id, int seq, bool final, const unsigned char *data) {
    const char *error = check_packet(id,seq);
    if (error) return error;
    unsigned char *frame = calloc(1, IMA_HEADER_BYTES + 1200);
    if (!frame) return "out of memory";
    size_t written = 0;
    if (mbedtls_base64_decode(frame + IMA_HEADER_BYTES,1200,&written,data,1600) || written != 1200) {
        free(frame);
        return "invalid data";
    }
    if (!seq) audio_stream_begin();
    size_t accepted = audio_stream_write_ima(frame, IMA_HEADER_BYTES + 1200);
    free(frame);
    if (accepted != 1200) { stop(); return "audio buffer unavailable"; }
    strcpy(stream_id,id);
    next = seq + 1;
    deadline = now_ms() + 2000;
    ending = final;
    if (final) audio_stream_end();
    return NULL;
}

bool device_speech(cJSON *args, char *out, size_t cap) {
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args,"id"));
    const char *data = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args,"data"));
    const char *error = "busy";
    if (!atomic_flag_test_and_set(&busy)) {
        if (data) {
            int seq = cJSON_GetObjectItemCaseSensitive(args,"seq")->valueint;
            bool final = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(args,"final"));
            error = push(id,seq,final,(const unsigned char *)data);
        } else if (!strcmp(id,stream_id)) {
            stop();
            error = NULL;
        } else error = "unknown stream";
        atomic_flag_clear(&busy);
    }
    if (error) snprintf(out,cap,"{\"error\":\"%s\"}",error);
    else snprintf(out,cap,"{\"ok\":true}");
    return !error;
}
