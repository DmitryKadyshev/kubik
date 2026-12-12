// Feed a deterministic short PCM stream through the production HTTP/SD worker.
#include "voice_local.h"
#include "ima_adpcm.h"
#include "mcp_json.h"
#include <strings.h>
#include <stdlib.h>
typedef struct { int event_id; const char *header_key,*header_value; void *user_data; } esp_http_client_event_t;
typedef struct {
    const char *url;
    int method,timeout_ms,disable_auto_redirect,crt_bundle_attach,buffer_size,buffer_size_tx;
    int (*event_handler)(esp_http_client_event_t *);
    void *user_data;
} esp_http_client_config_t;
typedef esp_http_client_config_t *esp_http_client_handle_t;
enum { HTTP_EVENT_ON_HEADER=1,HTTP_METHOD_POST,esp_crt_bundle_attach,ESP_ERR_NOT_SUPPORTED };
static unsigned requests,played;
static int left;
static bool closed,expect_sd,header_failure,header_timeout;
static int64_t tick;
static int64_t esp_timer_get_time(void) { return tick+=100; }
static int esp_http_client_fetch_headers(esp_http_client_handle_t c) {
    if (header_failure) {
        if (header_timeout) tick+=60000001;
        return -1;
    }
    esp_http_client_event_t e={HTTP_EVENT_ON_HEADER,"Content-Type","audio/pcm",c->user_data};
    return c->event_handler(&e);
}
static int esp_http_client_read(esp_http_client_handle_t c,char *p,int n) {
    assert(c && !closed);
    if (n>left) n=left;
    if (n>512) n=512;
    memset(p,1,n);
    left-=n;
    return n;
}
#define esp_http_client_init(c) (c)
#define esp_http_client_cleanup(c) (closed=true)
#define esp_http_client_is_complete_data_received(c) (!left)
#define esp_http_client_get_status_code(c) 200
#define esp_http_client_get_errno(c) ((void)c,header_failure?113:0)
#define esp_http_client_get_and_clear_last_tls_error(c,t,f) ((void)(f),0)
#define esp_http_client_write(c,d,n) ((void)(c),(n))
#define esp_http_client_set_header(c,k,v) 0
#define esp_http_client_open(c,n) (requests++,ESP_OK)
#define tls_mem_speech(enabled) ((void)(enabled))
#define vTaskDelay(ticks) ((void)0)
static unsigned audio_tts_begin(void) {
    assert(!expect_sd || (closed && left==0));
    return 800;
}
#define audio_stream_started_ms() ((uint32_t)(tick/1000))
#define audio_stream_played_ms() played
#define audio_stream_write_ima(f,n) (played+=40,480)
#define audio_stream_stop()
#define audio_stream_end()
#define audio_stream_drained() true
#define audio_stream_gaps(n,t) ((void)0)
bool voice_cancelled(void) { return cancel; }
int capture_frames(void) { return 0; }
void capture_decode(int i,int16_t *p) { (void)i; (void)p; }
const voice_config_t *voice_config(void) {
    static const voice_config_t config={.tts.base="https://test",.tts.model="fixture",.speed=100};
    return &config;
}
static void check_request(int bytes,bool sd,bool success) {
    left=bytes;
    expect_sd=sd;
    closed=false;
    played=requests=0;
    voice_diag_t diag;
    const char *error=voice_request("Test",NULL,0,&diag);
    assert(requests==1 && closed && diag.sd==sd && success==!error);
    assert((played>0)==success && !storage_bus_requested());
    assert(access(AUDIO+3,F_OK)!=0);
}

static void check_network_failure(bool timeout) {
    closed=false;
    played=requests=0;
    header_failure=true;
    header_timeout=timeout;
    voice_diag_t diag;
    assert(!strcmp(voice_request("Test",NULL,0,&diag),"network_error"));
    assert(requests==1 && closed && diag.sd && !played && !storage_bus_requested());
    assert(!strcmp(diag.stage,timeout?"deadline":"headers") && diag.socket_error==113);
    assert(access(AUDIO+3,F_OK)!=0);
    header_failure=header_timeout=false;
}
