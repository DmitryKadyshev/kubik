#include "agent_io.h"
#include "voice_local.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <stdio.h>
#include <string.h>

// The app task produces transcripts. A single HTTP task reads and acknowledges them.
#define DEPTH 4
typedef struct {
    unsigned seq;
    char id[26], language[3], text[321];
} message_t;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static message_t messages[DEPTH];
static unsigned head, pending, serial;
static char acknowledged[DEPTH][26];
static unsigned ack_slot;

bool agent_full(void) {
    portENTER_CRITICAL(&mux);
    bool full = pending == DEPTH;
    portEXIT_CRITICAL(&mux);
    return full;
}

void agent_input(const char *text, const char *language) {
    if (agent_full()) return;
    message_t m = {.seq = ++serial};
    snprintf(m.id,sizeof m.id,"%08x%08x-%08x",(unsigned)esp_random(),(unsigned)esp_random(),m.seq);
    snprintf(m.text,sizeof m.text,"%s",text);
    snprintf(m.language,sizeof m.language,"%s",language);
    portENTER_CRITICAL(&mux);
    messages[(head+pending)%DEPTH] = m;
    pending++;
    portEXIT_CRITICAL(&mux);
    push_event("voice_input",m.seq);
}

static bool encode(cJSON *j, char *out, size_t cap) {
    bool ok = j && cJSON_PrintPreallocated(j,out,cap,false);
    cJSON_Delete(j);
    if (!ok) snprintf(out,cap,"{\"error\":\"serialization failed\"}");
    return ok;
}

// Sequence zero selects the FIFO head. SSE references the exact item that triggered it.
bool agent_message(unsigned sequence, char *out, size_t cap) {
    message_t m = {0};
    portENTER_CRITICAL(&mux);
    for (unsigned i=0;i<pending;i++) {
        const message_t *p=&messages[(head+i)%DEPTH];
        if (!sequence || sequence==p->seq) { m=*p; break; }
    }
    portEXIT_CRITICAL(&mux);
    if (!m.seq) {
        snprintf(out,cap,"{\"message\":null}");
        return !sequence;
    }
    cJSON *j=cJSON_CreateObject();
    if (j && (!cJSON_AddStringToObject(j,"type","voice_input") ||
              !cJSON_AddStringToObject(j,"id",m.id) || !cJSON_AddStringToObject(j,"text",m.text) ||
              !cJSON_AddStringToObject(j,"language",m.language))) {
        cJSON_Delete(j);
        j=NULL;
    }
    return encode(j,out,cap);
}

static bool acknowledge(const char *id,char *out,size_t cap) {
    bool removed=false, duplicate=false;
    portENTER_CRITICAL(&mux);
    if (pending && !strcmp(messages[head].id,id)) {
        strcpy(acknowledged[ack_slot++%DEPTH],id);
        memset(&messages[head],0,sizeof messages[head]);
        head=(head+1)%DEPTH;
        pending--;
        removed=true;
    } else {
        for (unsigned i=0;i<DEPTH;i++) if (!strcmp(acknowledged[i],id)) duplicate=true;
    }
    portEXIT_CRITICAL(&mux);
    snprintf(out,cap,"%s",removed ? "{\"acknowledged\":true}" : duplicate ?
        "{\"acknowledged\":true,\"duplicate\":true}" : "{\"error\":\"not the pending message\"}");
    return removed || duplicate;
}

static const char *const labels[]={"idle","thinking","working","coding","using_tools","waiting","completed","error",NULL};
static const char *const moods[]={"neutral","happy","joy","love","sad","angry","surprised","confused","sleepy","thinking","wink","shy","proud","dizzy",NULL};
static const char *const actions[]={"none","wink","yawn","look","roll","sneeze","hiccup","puff","smile",NULL};
static const int defaults[]={0,9,1,9,6,7,2,4};
static int status_index;
static mascot_overlay_t base={.progress=-1,.gaze=-1}, speech;
static bool speaking;
static int64_t speech_start;

static int index_of(const char *const *values,const char *s,int fallback) {
    if (s) for (int i=0;values[i];i++) if (!strcmp(values[i],s)) return i;
    return fallback;
}

static const char *value(cJSON *args,const char *key) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args,key));
}

static bool describe(char *out,size_t cap) {
    portENTER_CRITICAL(&mux);
    mascot_overlay_t view=base;
    unsigned count=pending;
    bool talking=speaking;
    portEXIT_CRITICAL(&mux);
    cJSON *j=cJSON_CreateObject();
    if (j && (!cJSON_AddStringToObject(j,"status",labels[status_index]) ||
              !cJSON_AddStringToObject(j,"emotion",moods[view.emotion]) ||
              !cJSON_AddStringToObject(j,"text",view.text) ||
              !cJSON_AddNumberToObject(j,"progress",view.progress) ||
              !cJSON_AddNumberToObject(j,"pending",count) ||
              !cJSON_AddBoolToObject(j,"speech_active",talking))) {
        cJSON_Delete(j);
        j=NULL;
    }
    return encode(j,out,cap);
}

static void set_status(cJSON *args,bool for_speech) {
    int index=index_of(labels,value(args,"status"),0);
    const char *text=for_speech ? NULL : value(args,"text");
    const cJSON *progress=cJSON_GetObjectItemCaseSensitive(args,"progress");
    mascot_overlay_t next={.active=1,.gaze=-1,.progress=progress ? progress->valueint : -1};
    next.emotion=index_of(moods,for_speech ? NULL : value(args,"emotion"),defaults[index]);
    if (text) strcpy(next.text,text);
    else if (index) strcpy(next.text,labels[index]);
    else if (!next.emotion && !progress) next.active=0;
    portENTER_CRITICAL(&mux);
    base=next;
    status_index=index;
    portEXIT_CRITICAL(&mux);
}

static bool speak(cJSON *args,char *out,size_t cap) {
    if (!voice_prepare(value(args,"text"))) {
        snprintf(out,cap,"{\"error\":\"TTS unavailable or busy\"}");
        return false;
    }
    if (value(args,"status")) set_status(args,true);
    int emotion=index_of(moods,value(args,"emotion"),base.emotion);
    int action=index_of(actions,value(args,"animation"),0);
    portENTER_CRITICAL(&mux);
    speech=(mascot_overlay_t){.active=1,.emotion=emotion,.action=action,.progress=-1,.gaze=-1};
    speaking=true;
    speech_start=0;
    portEXIT_CRITICAL(&mux);
    voice_commit();
    snprintf(out,cap,"{\"queued\":true}");
    return true;
}

void agent_speech_done(void) {
    portENTER_CRITICAL(&mux);
    speaking=false;
    portEXIT_CRITICAL(&mux);
}

void agent_overlay(mascot_overlay_t *o,bool playing) {
    int64_t now=esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    if (playing && speaking) {
        if (!speech_start) speech_start=now;
        *o=speech;
        o->phase=(float)((now-speech_start)%1500000)/1500000.f;
    } else if (!playing && !o->active) *o=base;
    portEXIT_CRITICAL(&mux);
}

bool agent_command(const char *name,cJSON *args,char *out,size_t cap) {
    if (!strcmp(name,"kubik_next_message")) return agent_message(0,out,cap);
    if (!strcmp(name,"kubik_ack_message")) return acknowledge(value(args,"id"),out,cap);
    if (!strcmp(name,"kubik_speak")) return speak(args,out,cap);
    if (!strcmp(name,"kubik_set_status")) set_status(args,false);
    else if (strcmp(name,"kubik_agent_status")) return false;
    return describe(out,cap);
}
