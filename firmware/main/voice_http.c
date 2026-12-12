#include "storage_sd.h"
#include "voice_local.h"
#include "audio.h"
#include "tls_mem.h"
#include "ima_adpcm.h"
#include "mcp_json.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef esp_http_client_handle_t client_t;
static int64_t deadline, started_us;
// The single voice worker owns these until it publishes FINISHED.
static voice_diag_t *stats;
static unsigned elapsed_ms(void) { return (esp_timer_get_time()-started_us)/1000; }
static bool timed_out(void) { return voice_cancelled() || esp_timer_get_time()>=deadline; }

static bool send_all(client_t c,const void *ptr,int size) {
    const char *data=ptr;
    while (size>0 && !timed_out()) {
        int n=esp_http_client_write(c,data,size>960 ? 960 : size);
        if (n<=0) return false;
        data+=n;
        size-=n;
    }
    return size==0;
}

static void wav(uint8_t *h,uint32_t bytes) {
    memcpy(h,"RIFF....WAVEfmt \x10\0\0\0\1\0\1\0\x40\x1f\0\0\x80\x3e\0\0\2\0\x10\0data....",44);
    uint32_t size=36+bytes;
    memcpy(h+4,&size,4);
    memcpy(h+40,&bytes,4);
}

#define PART "--TessAudioBoundary\r\nContent-Disposition: form-data; name="
static bool upload(client_t c,const voice_config_t *v) {
    char form[512];
    const char *end="\r\n--TessAudioBoundary--\r\n";
    int n=snprintf(form,sizeof form,PART "\"model\"\r\n\r\n%s\r\n%s%s%s"
        PART "\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n",
        v->stt.model,*v->language ? PART "\"language\"\r\n\r\n" : "",v->language,*v->language ? "\r\n" : "");
    uint8_t header[44];
    int bytes=640*capture_frames();
    wav(header,bytes);
    if (esp_http_client_set_header(c,"Content-Type","multipart/form-data; boundary=TessAudioBoundary")!=ESP_OK ||
        esp_http_client_open(c,n+44+bytes+strlen(end))!=ESP_OK ||
        !send_all(c,form,n) || !send_all(c,header,44)) return false;
    int16_t pcm[320];
    for (int i=0;i<capture_frames();i++) {
        capture_decode(i,pcm);
        if (!send_all(c,pcm,sizeof pcm)) return false;
    }
    return send_all(c,end,strlen(end));
}

static bool synthesize(client_t c,const voice_config_t *v,const char *text) {
    cJSON *j=cJSON_CreateObject();
    bool ok=j && cJSON_AddStringToObject(j,"model",v->tts.model) && cJSON_AddStringToObject(j,"input",text) &&
        cJSON_AddStringToObject(j,"voice",v->voice) && cJSON_AddNumberToObject(j,"speed",v->speed/100.) &&
        cJSON_AddStringToObject(j,"response_format","pcm");
    char *data=ok ? cJSON_PrintUnformatted(j) : NULL;
    cJSON_Delete(j);
    ok=data && esp_http_client_set_header(c,"Content-Type","application/json")==ESP_OK &&
        esp_http_client_open(c,strlen(data))==ESP_OK && send_all(c,data,strlen(data));
    cJSON_free(data);
    return ok;
}

static int read_block(client_t c,void *buf,int cap) {
    int used=0;
    while (used<cap && !timed_out()) {
        int n=esp_http_client_read(c,(char *)buf+used,cap-used);
        if (n<0) return -1;
        if (!n) return esp_http_client_is_complete_data_received(c) ? used : -1;
        used+=n;
    }
    return used==cap ? used : -1;
}

static bool transcript(client_t c,char *out,size_t cap) {
    char *buf=malloc(2049);
    if (!buf) return false;
    int n=read_block(c,buf,2049);
    cJSON *j=n>0 && mcp_json_valid(buf,n) ? cJSON_ParseWithLength(buf,n) : NULL;
    free(buf);
    const char *s=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"text"));
    bool ok=s && s[strspn(s," \r\n\t")] && strlen(s)<cap;
    if (ok) {
        strcpy(out,s);
        for (char *p=out;*p;p++) if ((unsigned char)*p<32) *p=' ';
    }
    cJSON_Delete(j);
    return ok;
}

static bool play_frame(unsigned sent,int16_t *pcm,ima_state_t *encoder) {
    uint8_t frame[483];
    if (!sent) {
        if (!stats->sd) stats->first_ms=elapsed_ms();
        stats->window_ms=audio_tts_begin();
        if (!stats->window_ms) { stats->stage="ring_alloc"; return false; }
    }
    stats->stage="ring_write";
    ima_encode(encoder,pcm,960,frame);
    while (sent+40>audio_stream_played_ms()+stats->window_ms && !timed_out()) vTaskDelay(pdMS_TO_TICKS(20));
    if (!timed_out() && audio_stream_write_ima(frame,sizeof frame)==480) return true;
    audio_stream_stop();
    return false;
}

static bool finish_pcm(bool ok) {
    if (ok) stats->stage="drain";
    audio_stream_end();
    while (ok && !audio_stream_drained() && !timed_out()) vTaskDelay(pdMS_TO_TICKS(20));
    stats->played_ms=audio_stream_played_ms();
    if (stats->played_ms) stats->playback_start_ms=audio_stream_started_ms()-(uint32_t)(started_us/1000);
    audio_stream_gaps(&stats->gaps,&stats->gap_ms);
    audio_stream_stop();
    return ok && !timed_out();
}

static int read_pcm(client_t c,int16_t *pcm,unsigned sent) {
    if (!c) {
        stats->stage="sd_read";
        return timed_out() ? -1 : storage_read(pcm,1920);
    }
    stats->stage="read";
    int n=read_block(c,pcm,1920);
    if (n>=0) stats->download_ms=elapsed_ms();
    if (n>0 && (n&1)) { stats->stage="odd_pcm"; return -1; }
    if (!n && !sent) stats->stage="empty_pcm";
    return n;
}

static bool play_pcm(client_t c) {
    stats->stage="pcm_alloc";
    int16_t *pcm=malloc(1920);
    if (!pcm) return false;
    ima_state_t encoder={0};
    unsigned sent=0;
    bool ok=false;
    for (;;) {
        int n=read_pcm(c,pcm,sent);
        if (n<0) break;
        if (!n) { ok=sent!=0; break; }
        memset((char *)pcm+n,0,1920-n);
        if (!play_frame(sent,pcm,&encoder)) break;
        sent+=40;
        if (n<1920) { ok=true; break; }
    }
    free(pcm);
    if (!sent) return false;
    return finish_pcm(ok);
}

static bool download_pcm(client_t c,uint8_t *buf) {
    while (!timed_out()) {
        stats->stage="read";
        int n=read_block(c,buf,4096);
        if (n<0) return false;
        if (!n) break;
        if (!stats->file_bytes) stats->first_ms=elapsed_ms();
        stats->stage="sd_write";
        if (!storage_write(buf,n)) return false;
        stats->file_bytes+=n;
        if (n<4096) break;
    }
    stats->download_ms=elapsed_ms();
    stats->stage="length";
    return !timed_out() && stats->file_bytes && !(stats->file_bytes&1) &&
           esp_http_client_is_complete_data_received(c);
}

static bool preload(client_t c) {
    stats->stage="download_alloc";
    uint8_t *buf=malloc(4096);
    if (!buf) return false;
    bool ok=download_pcm(c,buf);
    free(buf);
    return ok;
}

static bool play_local(void) {
    stats->stage="sd_verify";
    deadline=esp_timer_get_time()+15000000;
    uint8_t *buf=malloc(4096);
    if (!buf) return false;
    bool valid=storage_verify(buf,4096,timed_out);
    free(buf);
    if (!valid || timed_out()) return false;
    deadline=esp_timer_get_time()+60000000;
    return play_pcm(NULL);
}

static esp_err_t response_header(esp_http_client_event_t *event) {
    if (event->event_id==HTTP_EVENT_ON_HEADER && !strcasecmp(event->header_key,"Content-Type")) {
        const char *type=event->header_value;
        *(bool *)event->user_data = !strncasecmp(type,"audio/pcm",9) ||
            !strncasecmp(type,"application/octet-stream",24) || !strncasecmp(type,"audio/raw",9);
    }
    return ESP_OK;
}

static const char *receive(client_t c,bool speech,bool *pcm,char *out,size_t cap) {
    stats->stage="headers";
    if (esp_http_client_fetch_headers(c)<0) return "network_error";
    int code=esp_http_client_get_status_code(c);
    stats->http=code;
    stats->stage="http";
    if (code==401 || code==403) return "provider_auth_error";
    if (code==429) return "provider_limit";
    if (code!=200) return "provider_error";
    stats->stage=speech ? "format" : "transcript";
    if (speech) return *pcm && (stats->sd ? preload(c) : play_pcm(c)) ? NULL : "playback_error";
    return transcript(c,out,cap) ? NULL : "transcript_error";
}

static void diagnose(client_t c,const char *error) {
    stats->total_ms=elapsed_ms();
    if (!error) { stats->stage="done"; return; }
    // A blocking HTTP operation can fail just as the overall deadline expires.
    // Keep its socket/TLS diagnostics before changing the visible stage.
    if (!strcmp(stats->stage,"read") || !strcmp(stats->stage,"headers") || !strcmp(stats->stage,"send")) {
        stats->socket_error=esp_http_client_get_errno(c);
        int flags=0;
        esp_err_t tls=esp_http_client_get_and_clear_last_tls_error(c,&stats->tls,&flags);
        if (!stats->tls && tls!=ESP_ERR_NOT_SUPPORTED) stats->tls=tls;
    }
    if (timed_out()) stats->stage=voice_cancelled() ? "cancelled" : "deadline";
}

static const char *transfer(const char *text,char *out,size_t cap) {
    const voice_config_t *v=voice_config();
    const provider_t *p=text ? &v->tts : &v->stt;
    char url[180],auth[268];
    snprintf(url,sizeof url,"%s/audio/%s",p->base,text ? "speech" : "transcriptions");
    bool pcm=false;
    esp_http_client_config_t cfg={
        .url=url, .method=HTTP_METHOD_POST, .timeout_ms=text ? 30000 : 10000, .disable_auto_redirect=true,
        .crt_bundle_attach=esp_crt_bundle_attach, .buffer_size=1024, .buffer_size_tx=1024,
        .event_handler=response_header, .user_data=&pcm
    };
    client_t c=esp_http_client_init(&cfg);
    if (!c) return "client_error";
    const char *error="network_error";
    deadline=started_us+60000000;
    stats->stage="send";
    snprintf(auth,sizeof auth,"Bearer %s",p->key);
    bool ok=!*p->key || esp_http_client_set_header(c,"Authorization",auth)==ESP_OK;
    bool secure_tts=text && !strncasecmp(url,"https://",8);
    if (ok && !timed_out() && (text ? synthesize(c,v,text) : upload(c,v))) {
        // Reserve after the handshake, before the audio ring fragments internal RAM.
        if (secure_tts) tls_mem_speech(true);
        error=receive(c,text!=NULL,&pcm,out,cap);
    }
    diagnose(c,error);
    esp_http_client_cleanup(c);
    if (secure_tts) tls_mem_speech(false);
    return error;
}

const char *voice_request(const char *text,char *out,size_t cap,voice_diag_t *diag) {
    stats=diag;
    *stats=(voice_diag_t){.stage="init",.tts=text!=NULL};
    started_us=esp_timer_get_time();
    if (text) {
        stats->fallback=storage_begin();
        stats->sd=!stats->fallback;
    }
    const char *error=transfer(text,out,cap);
    if (stats->sd) {
        if (!error && !play_local()) error="playback_error";
        if (!storage_finish() && !error) {
            stats->stage="sd_cleanup";
            error="storage_error";
        }
        if (!error) stats->stage="done";
        stats->total_ms=elapsed_ms();
    }
    return error;
}
