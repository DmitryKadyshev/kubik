#include "agent_io.h"
#include "mascot_api.h"
#include "standalone_mcp.h"
#include "app_internal.h"
#include "audio.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define COUNT 4
typedef struct { char id[33]; mascot_overlay_t view; int duration, ttl, sound, policy; int64_t accepted, started; uint32_t session; } job_t;
static job_t jobs[COUNT];
static unsigned count;
static SemaphoreHandle_t lock;
static const char *emotions[]={"neutral","happy","joy","love","sad","angry","surprised","confused","sleepy","thinking","wink","shy","proud","dizzy"};
static const char *actions[]={"none","wink","yawn","look","roll","sneeze","hiccup","puff","smile"};
static const char *gazes[]={"center","left","right","up","down"};
static const char *sounds[]={"none","success","error","notify"};
static const char *policies[]={"queue","immediate","drop_if_busy"};
static const char *strval(cJSON *j,const char *k){return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,k));}
static int lookup(const char *s,const char *const *a,int n){if(!s)return -1;for(int i=0;i<n;i++)if(!strcmp(s,a[i]))return i;return -1;}
static bool integer(cJSON *j,const char *k,int *v,int lo,int hi){cJSON *p=cJSON_GetObjectItemCaseSensitive(j,k);if(!p)return true;if(!cJSON_IsNumber(p)||!isfinite(p->valuedouble)||p->valuedouble<lo||p->valuedouble>hi||p->valuedouble!=p->valueint)return false;*v=p->valueint;return true;}
static bool valid_id(const char *s){if(!s||!s[0]||strlen(s)>32)return false;for(;*s;s++)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s=='-'||*s=='_'))return false;return true;}
static void reply_json(char *out,size_t cap,const char *id,const char *status){snprintf(out,cap,"{\"t\":\"mascot.ack\",\"id\":\"%s\",\"status\":\"%s\"}",id,status);}
static void ack(job_t *j,const char *status){if(j->session){char out[128];reply_json(out,sizeof out,j->id,status);link_send_json_in_session(out,j->session);}}
void mascot_api_init(void){lock=xSemaphoreCreateMutex();}
void mascot_api_command(cJSON *j,const char *type,uint32_t session,char *reply,size_t cap){
    const char *id=strval(j,"id");
    if(!strcmp(type,"mascot.capabilities")){snprintf(reply,cap,"{\"t\":\"mascot.capabilities\",\"version\":1,\"queue\":4,\"max_ms\":60000,\"actions\":[\"wink\",\"yawn\",\"look\",\"roll\",\"sneeze\",\"hiccup\",\"puff\",\"smile\"],\"features\":[\"emotion\",\"gaze\",\"text\",\"progress\",\"sound\",\"cancel\",\"status\",\"storage\"]}");return;}
    if(!lock){reply_json(reply,cap,"","unavailable");return;}
    if(!strcmp(type,"mascot.status")){xSemaphoreTake(lock,portMAX_DELAY);snprintf(reply,cap,"{\"t\":\"mascot.status\",\"queued\":%u,\"active\":\"%s\"}",count,count&&jobs[0].started?jobs[0].id:"");xSemaphoreGive(lock);return;}
    if(!valid_id(id)){reply_json(reply,cap,"","invalid");return;}
    if(!strcmp(type,"mascot.cancel")){xSemaphoreTake(lock,portMAX_DELAY);for(unsigned i=0;i<count;i++)if(!strcmp(jobs[i].id,id)&&jobs[i].session==session){jobs[i].ttl=0;xSemaphoreGive(lock);reply_json(reply,cap,id,"cancel_requested");return;}xSemaphoreGive(lock);reply_json(reply,cap,id,"not_found");return;}
    if(strcmp(type,"mascot.animate")){reply_json(reply,cap,id,"unsupported");return;}
    job_t n={.view={.emotion=-1,.gaze=-1,.progress=-1},.duration=3000,.ttl=30000,.accepted=esp_timer_get_time()/1000,.session=session};
    strcpy(n.id,id);
    const char *e=strval(j,"emotion"),*a=strval(j,"animation"),*g=strval(j,"gaze"),*s=strval(j,"sound"),*p=strval(j,"policy"),*t=strval(j,"text");
    if((e&&(n.view.emotion=lookup(e,emotions,EMO_COUNT))<0)||(a&&(n.view.action=lookup(a,actions,9))<0)||(g&&(n.view.gaze=lookup(g,gazes,5))<0)||(s&&(n.sound=lookup(s,sounds,4))<0)||(p&&(n.policy=lookup(p,policies,3))<0)||(t&&strlen(t)>96)||!integer(j,"duration_ms",&n.duration,250,60000)||!integer(j,"ttl_ms",&n.ttl,250,120000)||!integer(j,"progress",&n.view.progress,0,100)){reply_json(reply,cap,id,"invalid");return;}
    if(t)strcpy(n.view.text,t);
    if(n.view.emotion<0&&!n.view.action&&n.view.gaze<0&&n.view.progress<0&&!n.view.text[0]&&!n.sound){reply_json(reply,cap,id,"invalid");return;}
    xSemaphoreTake(lock,portMAX_DELAY);
    for(unsigned i=0;i<count;i++)if(!strcmp(jobs[i].id,id)&&jobs[i].session==session){xSemaphoreGive(lock);reply_json(reply,cap,id,"duplicate");return;}
    if(count==COUNT||(n.policy&&count)){xSemaphoreGive(lock);reply_json(reply,cap,id,"busy");return;}
    jobs[count++]=n;xSemaphoreGive(lock);reply_json(reply,cap,id,"queued");
}
static bool input_busy(void) {
    return s_setup || s_menu || s_pair_code[0] || s_power_off_at || !power_is_active(s_power) ||
        s_talk!=TALK_IDLE || s_srv!=SS_IDLE || s_act_own || s_gen>=0 || audio_mic_is_open() || app_voice_live_active();
}

void mascot_api_tick(void){
    if(!lock)return;
    int64_t now=esp_timer_get_time()/1000;
    job_t event={0}; const char *status=NULL;int sound=0;
    bool playing=audio_stream_playing();
    bool blocked=input_busy();
    bool busy=blocked || playing;
    xSemaphoreTake(lock,portMAX_DELAY);
    if(count && standalone_mcp_enabled() && !busy && power_is_active(s_power)) wake(false);
    face_lock();
    blocked=blocked || !g_face.mascot_skin || g_face.dark || g_face.menu.k>.01f || g_face.card_n ||
        g_face.power_reaction_t>0 || g_face.rub_in.down || g_face.mode==MODE_BOOT || g_face.mode==MODE_SETUP;
    busy=blocked || playing;
    g_face.mascot_overlay.active=0;
    if(count){
        job_t *j=&jobs[0];
        if(!j->ttl|| (j->session&&j->session!=link_session())||(!j->started&&now-j->accepted>=j->ttl)||(j->started&&(busy||now-j->started>=j->duration))||(!j->started&&busy&&j->policy)){
            status=!j->ttl?"cancelled":j->session&&j->session!=link_session()?"disconnected":j->started?(busy?"interrupted":"completed"):busy&&j->policy?"busy":"expired";
            event=*j;memmove(jobs,jobs+1,(--count)*sizeof *jobs);
        }else if(!busy){
            if(!j->started){j->started=now;event=*j;status="started";sound=j->sound;}
            g_face.mascot_overlay=j->view;g_face.mascot_overlay.active=1;g_face.mascot_overlay.phase=(float)(now-j->started)/j->duration;
            s_last_activity=now;
        }
    }
    if (!blocked) agent_overlay(&g_face.mascot_overlay,playing);
    face_unlock();xSemaphoreGive(lock);
    if(sound)audio_sfx(sound==1?SFX_SETUP_OK:sound==2?SFX_ERROR:SFX_NOTIFY);
    if(status){disp_wake();ack(&event,status);}
}
