// P0: bounded stateless MCP Streamable HTTP (JSON responses only).
// No public configuration endpoint; owner provisions a random token over USB.
#include "standalone_mcp.h"
#include "mascot_api.h"
#include "app_internal.h"
#include "app_nvs.h"
#include "wifi.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define PORT 8080
#define MAX_BODY 2048
#define TOKEN_LEN 64
static bool enabled;
static char token[TOKEN_LEN+1];
static httpd_handle_t server;
static int64_t retry_at;
static size_t heap_before,heap_after;
static const char *TAG="standalone_mcp";

static bool valid_token(const char *s){
    if(!s||strlen(s)!=TOKEN_LEN)return false;
    for(size_t i=0;i<TOKEN_LEN;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return false;
    return true;
}
bool standalone_mcp_enabled(void){return enabled;}
void standalone_mcp_load(void){
    if(KUBIK_CHARACTER!=CHARACTER_TESS||app_nvs_lock()!=ESP_OK)return;
    nvs_handle_t n;size_t len=sizeof token;
    if(app_nvs_ready_locked()&&nvs_open("kubik",NVS_READONLY,&n)==ESP_OK){
        enabled=nvs_get_str(n,"mcp_token",token,&len)==ESP_OK&&valid_token(token);
        nvs_close(n);
    }
    app_nvs_unlock();
}
void standalone_mcp_config(cJSON *j,char *reply,size_t cap){
    const cJSON *item=cJSON_GetObjectItemCaseSensitive(j,"enabled");
    const char *key=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"token"));
    if(KUBIK_CHARACTER!=CHARACTER_TESS||!cJSON_IsBool(item)||(cJSON_IsTrue(item)&&!valid_token(key))){
        snprintf(reply,cap,"{\"ok\":false,\"error\":\"enabled boolean and 64 lowercase hex token required\"}");return;
    }
    esp_err_t err=app_nvs_lock();
    if(err==ESP_OK){
        nvs_handle_t n;
        err=app_nvs_ready_locked()?nvs_open("kubik",NVS_READWRITE,&n):ESP_ERR_INVALID_STATE;
        if(err==ESP_OK){
            if(cJSON_IsTrue(item))err=nvs_set_str(n,"mcp_token",key);
            else {err=nvs_erase_key(n,"mcp_token");if(err==ESP_ERR_NVS_NOT_FOUND)err=ESP_OK;}
            if(err==ESP_OK)err=nvs_commit(n);
            nvs_close(n);
        }
        app_nvs_unlock();
    }
    snprintf(reply,cap,"{\"ok\":%s,\"reboot_required\":%s}",err==ESP_OK?"true":"false",err==ESP_OK?"true":"false");
}
static bool authorized(httpd_req_t *req){
    char auth[72];
    if(httpd_req_get_hdr_value_str(req,"Authorization",auth,sizeof auth)!=ESP_OK||strlen(auth)!=71||memcmp(auth,"Bearer ",7))return false;
    unsigned diff=0;for(size_t i=0;i<TOKEN_LEN;i++)diff|=(unsigned char)auth[7+i]^(unsigned char)token[i];
    return diff==0;
}
static cJSON *rpc_error(const cJSON *id,int code,const char *msg){
    cJSON *r=cJSON_CreateObject();if(!r)return NULL;
    cJSON_AddStringToObject(r,"jsonrpc","2.0");
    cJSON_AddItemToObject(r,"id",id?cJSON_Duplicate(id,1):cJSON_CreateNull());
    cJSON *e=cJSON_AddObjectToObject(r,"error");
    cJSON_AddNumberToObject(e,"code",code);cJSON_AddStringToObject(e,"message",msg);return r;
}
static cJSON *result(const cJSON *id,cJSON *data){
    cJSON *r=cJSON_CreateObject();if(!r){cJSON_Delete(data);return NULL;}
    cJSON_AddStringToObject(r,"jsonrpc","2.0");cJSON_AddItemToObject(r,"id",cJSON_Duplicate(id,1));cJSON_AddItemToObject(r,"result",data);return r;
}
static const char *tools_json="{\"tools\":["
"{\"name\":\"kubik_get_status\",\"description\":\"Memory and network diagnostics\",\"inputSchema\":{\"type\":\"object\"}},"
"{\"name\":\"kubik_capabilities\",\"description\":\"Mascot capabilities\",\"inputSchema\":{\"type\":\"object\"}},"
"{\"name\":\"kubik_animation_status\",\"description\":\"Animation queue status\",\"inputSchema\":{\"type\":\"object\"}},"
"{\"name\":\"kubik_animate\",\"description\":\"Temporary Mascot overlay\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\",\"maxLength\":32},\"emotion\":{\"type\":\"string\"},\"animation\":{\"type\":\"string\"},\"gaze\":{\"type\":\"string\"},\"sound\":{\"type\":\"string\"},\"text\":{\"type\":\"string\"},\"duration_ms\":{\"type\":\"integer\",\"minimum\":250,\"maximum\":60000},\"progress\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100},\"policy\":{\"type\":\"string\"}}}},"
"{\"name\":\"kubik_cancel\",\"description\":\"Cancel animation\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"properties\":{\"id\":{\"type\":\"string\"}}}}]}";
static cJSON *call_tool(cJSON *params){
    const char *name=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params,"name"));
    cJSON *args=cJSON_GetObjectItemCaseSensitive(params,"arguments");
    char out[512];bool error=false;
    if(!name||(args&&!cJSON_IsObject(args)))return NULL;
    if(!strcmp(name,"kubik_get_status")){
        snprintf(out,sizeof out,"{\"device\":\"%s\",\"mode\":\"standalone\",\"heap\":%u,\"heap_min\":%u,\"largest\":%u,\"heap_before_server\":%u,\"heap_after_server\":%u,\"uptime_ms\":%lld,\"wifi\":%s}",g_device_id,(unsigned)esp_get_free_heap_size(),(unsigned)esp_get_minimum_free_heap_size(),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_before,(unsigned)heap_after,(long long)(esp_timer_get_time()/1000),wifi_sta_connected()?"true":"false");
    }else{
        const char *type=!strcmp(name,"kubik_animate")?"mascot.animate":!strcmp(name,"kubik_cancel")?"mascot.cancel":!strcmp(name,"kubik_capabilities")?"mascot.capabilities":!strcmp(name,"kubik_animation_status")?"mascot.status":NULL;
        if(!type)return NULL;
        mascot_api_command(args,type,0,out,sizeof out);
        if(!strcmp(type,"mascot.animate")&&!strstr(out,"\"queued\""))error=true;
        if(!strcmp(type,"mascot.cancel")&&!strstr(out,"\"cancel_requested\""))error=true;
    }
    cJSON *r=cJSON_CreateObject();cJSON *a=cJSON_AddArrayToObject(r,"content");cJSON *t=cJSON_CreateObject();
    cJSON_AddStringToObject(t,"type","text");cJSON_AddStringToObject(t,"text",out);cJSON_AddItemToArray(a,t);
    if(error)cJSON_AddBoolToObject(r,"isError",true);return r;
}
static esp_err_t post(httpd_req_t *req){
    // No browser-origin requests, no anonymous tools or configuration.
    if(httpd_req_get_hdr_value_len(req,"Origin")||!authorized(req)){
        httpd_resp_set_status(req,"401 Unauthorized");httpd_resp_set_hdr(req,"WWW-Authenticate","Bearer");httpd_resp_sendstr(req,"");return ESP_FAIL;
    }
    if(req->content_len<=0||req->content_len>MAX_BODY){httpd_resp_set_status(req,"413 Payload Too Large");httpd_resp_sendstr(req,"");return ESP_FAIL;}
    char *buf=malloc(req->content_len+1);if(!buf){httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"memory");return ESP_FAIL;}
    size_t off=0;while(off<req->content_len){int n=httpd_req_recv(req,buf+off,req->content_len-off);if(n<=0){free(buf);return ESP_FAIL;}off+=n;}
    buf[off]=0;
    cJSON *j=cJSON_ParseWithLengthOpts(buf,off+1,NULL,1);free(buf);
    const cJSON *id=cJSON_GetObjectItemCaseSensitive(j,"id");
    const char *method=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"method"));
    const char *version=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"jsonrpc"));
    cJSON *r=NULL,*data=NULL,*params=cJSON_GetObjectItemCaseSensitive(j,"params");
    if(!cJSON_IsObject(j)||!method||!version||strcmp(version,"2.0")||(id&&!cJSON_IsString(id)&&!cJSON_IsNumber(id)))r=rpc_error(NULL,-32600,"Invalid request");
    else if(!id){cJSON_Delete(j);httpd_resp_set_status(req,"202 Accepted");return httpd_resp_sendstr(req,"");}
    else if(!strcmp(method,"initialize")){
        data=cJSON_Parse("{\"protocolVersion\":\"2025-03-26\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"kubik-standalone\",\"version\":\"0.1.0\"}}");
    }else if(!strcmp(method,"ping"))data=cJSON_CreateObject();
    else if(!strcmp(method,"tools/list"))data=cJSON_Parse(tools_json);
    else if(!strcmp(method,"tools/call")){data=call_tool(params);if(!data)r=rpc_error(id,-32602,"Invalid tool or arguments");}
    else r=rpc_error(id,-32601,"Method not found");
    if(!r&&data)r=result(id,data);
    cJSON_Delete(j);
    char *json=r?cJSON_PrintUnformatted(r):NULL;cJSON_Delete(r);
    if(!json){httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"memory");return ESP_FAIL;}
    httpd_resp_set_type(req,"application/json");httpd_resp_set_hdr(req,"Cache-Control","no-store");
    esp_err_t err=httpd_resp_sendstr(req,json);cJSON_free(json);return err;
}
static esp_err_t other(httpd_req_t *req){
    if(!authorized(req)||httpd_req_get_hdr_value_len(req,"Origin"))httpd_resp_set_status(req,"401 Unauthorized");
    else httpd_resp_set_status(req,"405 Method Not Allowed");
    return httpd_resp_sendstr(req,"");
}
void standalone_mcp_tick(void){
    if(!enabled)return;
    bool ready=wifi_sta_connected()&&!wifi_ap_active()&&!s_setup;
    if(!ready){if(server){httpd_stop(server);server=NULL;}return;}
    if(server||esp_timer_get_time()<retry_at)return;
    retry_at=esp_timer_get_time()+10000000;
    heap_before=esp_get_free_heap_size();
    httpd_config_t cfg=HTTPD_DEFAULT_CONFIG();cfg.server_port=PORT;cfg.ctrl_port=32771;cfg.stack_size=6144;cfg.max_open_sockets=2;cfg.max_uri_handlers=3;cfg.recv_wait_timeout=3;cfg.send_wait_timeout=3;cfg.lru_purge_enable=true;
    if(httpd_start(&server,&cfg)!=ESP_OK){server=NULL;return;}
    const httpd_uri_t p={.uri="/mcp",.method=HTTP_POST,.handler=post};
    const httpd_uri_t g={.uri="/mcp",.method=HTTP_GET,.handler=other};
    const httpd_uri_t d={.uri="/mcp",.method=HTTP_DELETE,.handler=other};
    if(httpd_register_uri_handler(server,&p)!=ESP_OK||httpd_register_uri_handler(server,&g)!=ESP_OK||httpd_register_uri_handler(server,&d)!=ESP_OK){httpd_stop(server);server=NULL;return;}
    heap_after=esp_get_free_heap_size();
    ESP_LOGI(TAG,"MCP port %d, heap before=%u after=%u",PORT,(unsigned)heap_before,(unsigned)heap_after);
}
