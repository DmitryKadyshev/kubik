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
#define UNTIL_SPEECH_END (-1)
static int64_t completed_until;

// Only the current status owns its expiry. Replacing it cancels any pending reset.
static void expire_locked(int64_t now) {
    if (!completed_until || completed_until>now) return;
    if (completed_until==UNTIL_SPEECH_END && speaking) return;
    completed_until=0;
    status_index=0;
    base=(mascot_overlay_t){.progress=-1,.gaze=-1};
}

static int index_of(const char *const *values,const char *s,int fallback) {
    if (s) for (int i=0;values[i];i++) if (!strcmp(values[i],s)) return i;
    return fallback;
}

static const char *value(cJSON *args,const char *key) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args,key));
}

static bool describe(char *out,size_t cap) {
    portENTER_CRITICAL(&mux);
    expire_locked(esp_timer_get_time());
    int index=status_index;
    mascot_overlay_t view=base;
    unsigned count=pending;
    bool talking=speaking;
    portEXIT_CRITICAL(&mux);
    cJSON *j=cJSON_CreateObject();
    if (j && (!cJSON_AddStringToObject(j,"status",labels[index]) ||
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

static void install_locked(int index,mascot_overlay_t next,bool for_speech) {
    completed_until=0;
    if (!strcmp(labels[index],"completed"))
        completed_until=for_speech ? UNTIL_SPEECH_END : esp_timer_get_time()+3000000;
    base=next;
    status_index=index;
}

static mascot_overlay_t make_status(cJSON *args,int index,bool for_speech) {
    const char *text=for_speech ? NULL : value(args,"text");
    const cJSON *progress=cJSON_GetObjectItemCaseSensitive(args,"progress");
    mascot_overlay_t next={.active=1,.gaze=-1,.progress=progress ? progress->valueint : -1};
    next.emotion=index_of(moods,for_speech ? NULL : value(args,"emotion"),defaults[index]);
    if (text) strcpy(next.text,text);
    else if (index) strcpy(next.text,labels[index]);
    else if (!next.emotion && !progress) next.active=0;
    return next;
}

static void set_status(cJSON *args,mascot_overlay_t *reply) {
    const char *status=value(args,"status");
    int index=index_of(labels,status,0);
    mascot_overlay_t next=make_status(args,index,reply!=NULL);
    portENTER_CRITICAL(&mux);
    expire_locked(esp_timer_get_time());
    if (!reply || status) install_locked(index,next,reply!=NULL);
    if (reply) {
        speech=*reply;
        if (speech.emotion<0) speech.emotion=base.emotion;
        speaking=true;
        speech_start=0;
    }
    portEXIT_CRITICAL(&mux);
}

static bool speak(cJSON *args,char *out,size_t cap) {
    if (!voice_prepare(value(args,"text"))) {
        snprintf(out,cap,"{\"error\":\"TTS unavailable or busy\"}");
        return false;
    }
    mascot_overlay_t reply={.active=1,.progress=-1,.gaze=-1};
    reply.emotion=index_of(moods,value(args,"emotion"),-1);
    reply.action=index_of(actions,value(args,"animation"),0);
    set_status(args,&reply);
    voice_commit();
    snprintf(out,cap,"{\"queued\":true}");
    return true;
}

void agent_speech_done(void) {
    portENTER_CRITICAL(&mux);
    speaking=false;
    expire_locked(esp_timer_get_time());
    portEXIT_CRITICAL(&mux);
}

void agent_overlay(mascot_overlay_t *o,bool playing) {
    int64_t now=esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    expire_locked(now);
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
    if (!strcmp(name,"kubik_set_status")) set_status(args,NULL);
    else if (strcmp(name,"kubik_agent_status")) return false;
    return describe(out,cap);
}
