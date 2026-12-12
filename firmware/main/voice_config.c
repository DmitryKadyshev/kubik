#include "voice_local.h"
#include "app_nvs.h"
#include "nvs.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static voice_config_t config = {
    .stt.model="gpt-4o-mini-transcribe", .tts.model="gpt-4o-mini-tts",
    .voice="alloy", .speed=100
};
const voice_config_t *voice_config(void) { return &config; }

static bool storage(voice_config_t *value, bool write) {
    if (app_nvs_lock() != ESP_OK) return false;
    nvs_handle_t n;
    esp_err_t err = ESP_FAIL;
    size_t size = sizeof *value;
    if (app_nvs_ready_locked() && nvs_open("kubik",write ? NVS_READWRITE : NVS_READONLY,&n) == ESP_OK) {
        err = write ? nvs_set_blob(n,"voice_v1",value,size) : nvs_get_blob(n,"voice_v1",value,&size);
        if (write && err == ESP_OK) err = nvs_commit(n);
        nvs_close(n);
    }
    app_nvs_unlock();
    return err == ESP_OK && size == sizeof *value;
}

static bool ascii(const char *s, size_t cap) {
    if (!s || strnlen(s,cap) >= cap) return false;
    for (; *s; s++) if (*s < 33 || *s > 126) return false;
    return true;
}

static bool valid_base(const char *s) {
    if (!*s) return true;
    const char *host = !strncmp(s,"https://",8) ? s+8 : !strncmp(s,"http://",7) ? s+7 : NULL;
    if (!host || !*host || *host == '/' || host[strlen(host)-1] == '/') return false;
    return !host[strspn(host,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_:/")];
}

static bool valid_provider(const provider_t *p) {
    return ascii(p->base,sizeof p->base) && valid_base(p->base) &&
        ascii(p->model,sizeof p->model) && p->model[0] && ascii(p->key,sizeof p->key);
}

static bool valid(const voice_config_t *v) {
    const char *lang = v->language;
    if (*lang && (strlen(lang)!=2 || strspn(lang,"abcdefghijklmnopqrstuvwxyz")!=2)) return false;
    return valid_provider(&v->stt) && valid_provider(&v->tts) &&
        ascii(v->voice,sizeof v->voice) && v->voice[0] && v->speed >= 25 && v->speed <= 400;
}

void voice_load(void) {
    voice_config_t *v = calloc(1,sizeof *v);
    if (!v) return;
    if (storage(v,false) && memchr(v->language,0,sizeof v->language) &&
        memchr(v->voice,0,sizeof v->voice) && valid(v)) config = *v;
    free(v);
}

static bool field(const cJSON *j,const char *name,char *out,size_t cap) {
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,name));
    if (!ascii(s,cap)) return false;
    strcpy(out,s);
    return true;
}

static bool provider(const cJSON *j,provider_t *p) {
    if (!cJSON_IsObject(j)) return false;
    bool key = cJSON_GetObjectItemCaseSensitive(j,"key") != NULL;
    if (cJSON_GetArraySize(j) != 2 + key) return false;
    const char *base = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"base"));
    // A changed destination must never inherit credentials for another server.
    if (!base || (strcmp(base,p->base) && p->key[0] && !key)) return false;
    return field(j,"base",p->base,sizeof p->base) && field(j,"model",p->model,sizeof p->model) &&
        (!key || field(j,"key",p->key,sizeof p->key));
}

static bool parse_config(const cJSON *j,voice_config_t *v) {
    const cJSON *speed = cJSON_GetObjectItemCaseSensitive(j,"speed");
    if (cJSON_GetArraySize(j)!=5 || !cJSON_IsNumber(speed) || speed->valuedouble!=speed->valueint) return false;
    v->speed = speed->valueint;
    return provider(cJSON_GetObjectItemCaseSensitive(j,"stt"),&v->stt) &&
        provider(cJSON_GetObjectItemCaseSensitive(j,"tts"),&v->tts) &&
        field(j,"language",v->language,sizeof v->language) &&
        field(j,"voice",v->voice,sizeof v->voice) && valid(v);
}

bool voice_save(const cJSON *args) {
    if (!voice_claim_config()) return false;
    voice_config_t *next = malloc(sizeof *next);
    if (!next) { voice_release_config(); return false; }
    *next = config;
    bool ok = parse_config(args,next) && storage(next,true);
    if (ok) config = *next;
    free(next);
    voice_release_config();
    return ok;
}

static bool describe(cJSON *j,const char *name,const provider_t *p) {
    cJSON *item = cJSON_AddObjectToObject(j,name);
    return item && cJSON_AddStringToObject(item,"base",p->base) &&
        cJSON_AddStringToObject(item,"model",p->model) && cJSON_AddBoolToObject(item,"has_key",p->key[0]!=0);
}

char *voice_public_config(void) {
    cJSON *j = cJSON_CreateObject();
    bool ok = j && describe(j,"stt",&config.stt) && describe(j,"tts",&config.tts) &&
        cJSON_AddStringToObject(j,"language",config.language) && cJSON_AddStringToObject(j,"voice",config.voice) &&
        cJSON_AddNumberToObject(j,"speed",config.speed);
    char *result = ok ? cJSON_PrintUnformatted(j) : NULL;
    cJSON_Delete(j);
    return result;
}
