#include "agent_io.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) assert(!(*(m))++)
#define portEXIT_CRITICAL(m) assert(--(*(m))==0)
static unsigned pushed;
static int64_t now=100;
static int64_t esp_timer_get_time(void) { return now; }
static unsigned esp_random(void) { return 1; }
static void push_event(const char *name,unsigned seq) {
    assert(!strcmp(name,"voice_input"));
    pushed=seq;
}
static bool accept;
static int commits;
static bool voice_prepare(const char *text) { return *text && accept; }
static void voice_commit(void) { commits++; }

/* PRODUCTION_AGENT_IO */

static void inbox(void) {
    char out[896],id[26];
    assert(agent_message(0,out,sizeof out) && strstr(out,"null"));
    char text[321];
    memset(text,'"',320);
    text[320]=0;
    agent_input(text,"ru");
    strcpy(id,messages[0].id);
    agent_input("next","en");
    assert(agent_message(pushed,out,sizeof out) && strstr(out,"next"));
    assert(agent_message(0,out,sizeof out) && strstr(out,id));
    assert(!acknowledge(messages[1].id,out,sizeof out));
    agent_input("third","");
    agent_input("fourth","");
    agent_input("overflow","");
    assert(agent_full() && pushed==4);
    assert(acknowledge(id,out,sizeof out) && !agent_full());
    assert(acknowledge(id,out,sizeof out) && strstr(out,"duplicate"));
    assert(!agent_message(1,out,sizeof out));
    agent_input("fifth","");
    assert(agent_full() && agent_message(0,out,sizeof out) && strstr(out,"next"));
}

static void expressions(void) {
    char out[896];
    cJSON *j=cJSON_Parse("{\"status\":\"coding\",\"progress\":30}");
    assert(agent_command("kubik_set_status",j,out,sizeof out));
    assert(strstr(out,"thinking"));
    cJSON_Delete(j);
    mascot_overlay_t o={0};
    agent_overlay(&o,false);
    assert(o.active && o.progress==30);
    j=cJSON_Parse("{\"text\":\"Hi\",\"emotion\":\"joy\",\"animation\":\"wink\"}");
    assert(!agent_command("kubik_speak",j,out,sizeof out) && !commits);
    accept=true;
    assert(agent_command("kubik_speak",j,out,sizeof out) && commits==1);
    agent_overlay(&o,true);
    assert(o.emotion==2 && o.action==1);
    agent_speech_done();
    o.active=0;
    agent_overlay(&o,false);
    assert(o.progress==30 && o.emotion==9);
    cJSON_Delete(j);
}

static void completion(void) {
    char out[896];
    mascot_overlay_t o={0};
    cJSON *done=cJSON_Parse("{\"status\":\"completed\",\"text\":\"Done\"}");
    cJSON *work=cJSON_Parse("{\"status\":\"working\"}");
    assert(agent_command("kubik_set_status",done,out,sizeof out));
    now+=2999999;
    agent_overlay(&o,false);
    assert(o.active && !strcmp(o.text,"Done"));
    now++;
    assert(agent_command("kubik_agent_status",NULL,out,sizeof out));
    assert(strstr(out,"\"status\":\"idle\""));
    assert(agent_command("kubik_speak",done,out,sizeof out));
    now+=60000000;
    agent_overlay(&o,true);
    assert(o.active && o.emotion==2);
    agent_speech_done();
    o.active=0;
    agent_overlay(&o,false);
    assert(!o.active && !o.text[0] && o.progress==-1 && !o.emotion);
    assert(agent_command("kubik_speak",done,out,sizeof out));
    assert(agent_command("kubik_set_status",work,out,sizeof out));
    agent_speech_done();
    now+=5000000;
    assert(agent_command("kubik_agent_status",NULL,out,sizeof out));
    assert(strstr(out,"\"status\":\"working\""));
    cJSON_Delete(done);
    cJSON_Delete(work);
}

int main(void) {
    inbox();
    expressions();
    completion();
    puts("Agent FIFO, SSE selection, duplicate ACK, speech and status restoration passed");
}
