// Exercise production validation and persistence with a bounded NVS double.
#define _POSIX_C_SOURCE 200809L
#include "voice_local.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int nvs_handle_t;
typedef int esp_err_t;
enum {ESP_OK,ESP_FAIL,NVS_READONLY,NVS_READWRITE};
static bool locked,occupied,fail_commit;
static voice_config_t saved;
bool voice_claim_config(void) { if (occupied) return false; occupied=true; return true; }
void voice_release_config(void) { occupied=false; }
static int app_nvs_lock(void) { assert(!locked); locked=true; return ESP_OK; }
static bool app_nvs_ready_locked(void) { return locked; }
static void app_nvs_unlock(void) { locked=false; }
static int nvs_open(const char *ns,int mode,int *out) {
    (void)mode; assert(locked && !strcmp(ns,"kubik")); *out=1; return ESP_OK;
}
static void nvs_close(int handle) { assert(handle==1 && locked); }
static int nvs_get_blob(int handle,const char *key,void *v,size_t *size) {
    assert(handle==1 && locked && !strcmp(key,"voice_v1") && *size==sizeof saved);
    memcpy(v,&saved,*size); return ESP_OK;
}
static int nvs_set_blob(int handle,const char *key,const void *v,size_t size) {
    assert(handle==1 && locked && !strcmp(key,"voice_v1") && size==sizeof saved);
    if (!fail_commit) memcpy(&saved,v,size);
    return ESP_OK;
}
static int nvs_commit(int handle) { assert(locked && handle==1); return fail_commit ? ESP_FAIL : ESP_OK; }

/* PRODUCTION_VOICE_CONFIG */

int main(void) {
    cJSON *j=cJSON_Parse("{\"stt\":{\"base\":\"http://test/v1\",\"model\":\"recognition\",\"key\":\"fake-only\"},"
                         "\"tts\":{\"base\":\"https://other/v1\",\"model\":\"synthesis\"},"
                         "\"language\":\"ru\",\"voice\":\"alloy\",\"speed\":125}");
    assert(voice_save(j));
    memset(&config,0,sizeof config);
    voice_load();
    assert(!strcmp(config.stt.key,"fake-only") && config.speed==125);
    char *public=voice_public_config();
    assert(public && !strstr(public,"fake-only") && strstr(public,"\"has_key\":true"));
    cJSON_free(public);
    cJSON *stt=cJSON_GetObjectItem(j,"stt");
    cJSON_DeleteItemFromObject(stt,"key");
    assert(voice_save(j) && !strcmp(config.stt.key,"fake-only"));
    cJSON_SetValuestring(cJSON_GetObjectItem(stt,"base"),"http://other/v1");
    assert(!voice_save(j));
    cJSON_AddStringToObject(stt,"key","");
    fail_commit=true;
    assert(!voice_save(j) && config.stt.key[0]);
    fail_commit=false;
    assert(voice_save(j) && !config.stt.key[0]);
    cJSON_SetValuestring(cJSON_GetObjectItem(stt,"base"),"http://user@other/v1");
    assert(!voice_save(j));
    cJSON_SetValuestring(cJSON_GetObjectItem(stt,"base"),"http://other/v1");
    cJSON_SetNumberValue(cJSON_GetObjectItem(j,"speed"),401);
    assert(!voice_save(j));
    assert(!locked && !occupied);
    cJSON_Delete(j);
    puts("Voice preferences, key redaction, destination changes and NVS errors passed");
}
