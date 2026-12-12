#include "agent_io.h"
#include "voice_local.h"
#include "audio.h"
#include "device_api.h"
#include "app_internal.h"
#include "board.h"
#include "wifi.h"
#include "standalone_mcp.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static atomic_int screen_request;
static portMUX_TYPE input_lock = portMUX_INITIALIZER_UNLOCKED;
typedef struct { unsigned seq; const char *name; } input_t;
static input_t recent[8];
static unsigned sequence;

void device_input(const app_ev_t *event) {
    static const char *const names[] = {
        [EV_PTT_DOWN]="key_down", [EV_PTT_UP]="key_up", [EV_BOOT_SHORT]="boot",
        [EV_BOOT_LONG]="boot_long", [EV_PWR_SHORT]="power", [EV_PWR_LONG]="power_long",
        [EV_TAP]="tap", [EV_PET]="pet", [EV_SHAKE]="shake", [EV_PICKUP]="pickup",
        [EV_TOUCH_DOWN]="touch", [EV_TOUCH_UP]="release", [EV_SWIPE_UP]="swipe_up"
    };
    unsigned type = event->type;
    if (!standalone_mcp_listening() || type >= sizeof names / sizeof *names || !names[type]) return;
    if ((type == EV_BOOT_LONG && event->a) || s_setup) return;
    portENTER_CRITICAL(&input_lock);
    sequence++;
    recent[(sequence-1)%8] = (input_t){sequence,names[type]};
    unsigned seq=sequence;
    portEXIT_CRITICAL(&input_lock);
    push_event(names[type],seq);
}

static void inputs(char *out, size_t cap) {
    input_t snapshot[8];
    portENTER_CRITICAL(&input_lock);
    memcpy(snapshot,recent,sizeof recent);
    unsigned end = sequence;
    portEXIT_CRITICAL(&input_lock);
    size_t off = snprintf(out,cap,"{\"events\":[");
    for (unsigned i = end > 8 ? end-8 : 0; i < end && off < cap; i++) {
        input_t item = snapshot[i%8];
        off += snprintf(out+off,cap-off,"{\"seq\":%u,\"type\":\"%s\"}%s",
                        item.seq,item.name,i+1 == end ? "" : ",");
    }
    if (off < cap) snprintf(out+off,cap-off,"]}");
}

bool device_origin(const char *origin) {
    device_status_t net = {0};
    wifi_status(&net);
    char expected[40];
    snprintf(expected,sizeof expected,"http://%s:8080",net.ip);
    return net.ip[0] && !strcmp(origin,expected);
}

void device_status_fields(char *out, size_t cap) {
    power_status_t power;
    pmic_read(&power);
    power_state_t state = s_power;
    const char *screen = state == PWR_DARK_MANUAL ? "manual" :
        power_is_dark(state) || power_is_asleep(state) ? "asleep" : state == PWR_DIMMED ? "dim" : "awake";
    snprintf(out,cap,"\"brightness\":%d,\"volume\":%d,\"ui_volume\":%d,\"screen\":\"%s\","
             "\"battery_pct\":%d,\"battery_mv\":%d,\"charging\":%s,\"usb_power\":%s,\"played_ms\":%u",
             g_settings.brightness,g_settings.volume,g_settings.ui_volume,screen,
             power.battery_pct,power.battery_mv,power.charging?"true":"false",power.usb_power?"true":"false",
             (unsigned)audio_stream_played_ms());
}

void device_screen_tick(void) {
    int command = atomic_exchange(&screen_request,0);
    if (!command || s_setup || s_power == PWR_DARK_MANUAL) return;
    if (command == 1) power_fire(PE_WAKE,false);
    else power_fire(PE_DARK_NOW,false);
}

static bool voice_command(const char *name,cJSON *args,char *out,size_t cap) {
    if (!strcmp(name,"kubik_voice_status")) { voice_status(out,cap); return true; }
    bool ok=voice_say(args->child->valuestring);
    snprintf(out,cap,"%s",ok ? "{\"queued\":true}" : "{\"error\":\"TTS unavailable or busy\"}");
    return ok;
}

bool device_command(const char *name, cJSON *args, char *out, size_t cap) {
    if (!strcmp(name,"kubik_say") || !strcmp(name,"kubik_voice_status")) return voice_command(name,args,out,cap);
    if (!strcmp(name,"kubik_speech")) return device_speech(args,out,cap);
    if (!strcmp(name,"kubik_card")) { app_card(args,out,cap); return true; }
    if (!strcmp(name,"kubik_events")) { inputs(out,cap); return true; }
    if (!strcmp(name,"kubik_settings")) {
        app_set_preferences(args,out,cap);
        return strstr(out,"\"ok\":true") != NULL;
    }
    if (strcmp(name,"kubik_screen")) return agent_command(name,args,out,cap);
    if (s_power == PWR_DARK_MANUAL || s_setup) {
        snprintf(out,cap,"{\"error\":\"screen locked\"}");
        return false;
    }
    int empty = 0;
    int command = !strcmp(args->child->valuestring,"wake") ? 1 : 2;
    bool ok = atomic_compare_exchange_strong(&screen_request,&empty,command);
    snprintf(out,cap,"%s",ok ? "{\"queued\":true}" : "{\"error\":\"busy\"}");
    return ok;
}
