// One owner for all FAT operations. Status readers only copy the last snapshot.
#include "storage_sd.h"
#include "storage_mode.h"
#include "board.h"
#include "app_nvs.h"
#include "nvs.h"
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "esp_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"
#include <stdio.h>
#include <stdatomic.h>

#define ROOT "0:/KUBIK"
#define TMP ROOT "/TMP"
#define AUDIO TMP "/TTS.PCM"
#define TEST TMP "/TEST.PRM"
#define OWNER TMP "/OWNER.ID"
#define MOUNT "/sdcard"

typedef struct {
    const char *state, *error, *fs;
    uint64_t capacity, available;
    bool writable, mounted;
    storage_mode_t mode;
} volume_t;
static volume_t vol={.state="disabled"}, snapshot={.state="disabled"};
static portMUX_TYPE guard=portMUX_INITIALIZER_UNLOCKED;
static atomic_bool busy;
bool storage_bus_requested(void) { return atomic_load(&busy); }
static const char *json_bool(bool value) { return value?"true":"false"; }
static sdmmc_card_t *card;
static const char *const modes[]={"auto","ram","sd"};
static FIL stream;
static bool opened;
static unsigned size, remaining;
static uint32_t checksum;

static bool claim(void) {
    portENTER_CRITICAL(&guard);
    bool ok=!busy;
    if (ok) busy=true;
    portEXIT_CRITICAL(&guard);
    return ok;
}
static void release(void) {
    portENTER_CRITICAL(&guard);
    snapshot=vol;
    busy=false;
    portEXIT_CRITICAL(&guard);
}
static bool fail(const char *reason) {
    vol.state="error";
    vol.error=reason;
    vol.writable=false;
    return false;
}

static bool persist(bool write, uint8_t *mode) {
    if (app_nvs_lock()!=ESP_OK) return false;
    nvs_handle_t n;
    esp_err_t err=ESP_FAIL;
    if (app_nvs_ready_locked() && nvs_open("kubik",write?NVS_READWRITE:NVS_READONLY,&n)==ESP_OK) {
        err=write?nvs_set_u8(n,"storage_mode",*mode):nvs_get_u8(n,"storage_mode",mode);
        if (write && err==ESP_OK) err=nvs_commit(n);
        nvs_close(n);
    }
    app_nvs_unlock();
    return err==ESP_OK;
}

void sd_card_info(char *out,size_t cap) {
    portENTER_CRITICAL(&guard);
    volume_t v=snapshot;
    bool held=busy;
    portEXIT_CRITICAL(&guard);
    const char *why=storage_reason(v.mode,v.writable,v.error);
    snprintf(out,cap,"{\"state\":\"%s\",\"mode\":\"%s\",\"active\":\"%s\",\"tts_mode\":\"%s\","
             "\"capacity_bytes\":%llu,\"free_bytes\":%llu,\"filesystem\":\"%s\","
             "\"busy\":%s,\"mounted\":%s,\"writable\":%s,\"last_error\":%s%s%s,\"fallback\":%s%s%s}",
             held?"busy":v.state,modes[v.mode],why?"ram":"sd",why?"adaptive":"preload",
             (unsigned long long)v.capacity,(unsigned long long)v.available,v.fs?v.fs:"unknown",
             json_bool(held),json_bool(v.mounted),json_bool(v.writable),
             v.error?"\"":"",v.error?v.error:"null",v.error?"\"":"",
             why?"\"":"",why?why:"null",why?"\"":"");
}

// Only this FAT volume is registered. Check the drive rather than assuming a FAT subtype.
static bool space(void) {
    FATFS *fs;
    DWORD clusters;
    if (f_getfree("0:",&clusters,&fs)!=FR_OK) return fail("space");
    vol.fs=fs->fs_type==FS_FAT32?"FAT32":fs->fs_type==FS_FAT16?"FAT16":"FAT12";
    uint64_t unit=(uint64_t)fs->csize*card->csd.sector_size;
    vol.capacity=(fs->n_fatent-2)*unit;
    vol.available=clusters*unit;
    if (vol.available>=STORAGE_AUDIO_MAX+512*1024) return true;
    fail("low_space");
    vol.state="full";
    return false;
}

static bool remove_temp(const char *path) {
    FRESULT r=f_unlink(path);
    return r==FR_OK || r==FR_NO_FILE;
}
static bool directory(const char *path) {
    FRESULT r=f_mkdir(path);
    return r==FR_OK || r==FR_EXIST;
}

// Never adopt an existing temporary file from an unmarked directory.
static bool marker(void) {
    static const char id[]="Kubik Tess temporary audio v1";
    char buf[sizeof id+1];
    UINT n=0;
    FRESULT r=f_open(&stream,OWNER,FA_READ);
    if (r==FR_OK) {
        bool match=f_read(&stream,buf,sizeof buf,&n)==FR_OK && n==sizeof id && !memcmp(buf,id,n);
        return f_close(&stream)==FR_OK && match;
    }
    if (r!=FR_NO_FILE || f_stat(AUDIO,NULL)!=FR_NO_FILE || f_stat(TEST,NULL)!=FR_NO_FILE) return false;
    if (f_open(&stream,OWNER,FA_WRITE|FA_CREATE_NEW)!=FR_OK) return false;
    bool ok=f_write(&stream,id,sizeof id,&n)==FR_OK && n==sizeof id;
    return f_close(&stream)==FR_OK && ok;
}
static bool cleanup(void) {
    return marker() && remove_temp(TEST) && remove_temp(AUDIO);
}
static bool probe(void) {
    static const char sample[]="Tess storage test";
    char data[sizeof sample];
    UINT n;
    if (f_open(&stream,TEST,FA_WRITE|FA_CREATE_NEW)!=FR_OK) return false;
    bool ok=f_write(&stream,sample,sizeof sample,&n)==FR_OK && n==sizeof sample;
    if (f_close(&stream)!=FR_OK) ok=false;
    if (ok && f_open(&stream,TEST,FA_READ)==FR_OK) {
        ok=f_read(&stream,data,sizeof data,&n)==FR_OK && n==sizeof data && !memcmp(data,sample,n);
        if (f_close(&stream)!=FR_OK) ok=false;
    } else ok=false;
    return remove_temp(TEST) && ok;
}
static void unmount(void) {
    if (card && esp_vfs_fat_sdcard_unmount(MOUNT,card)!=ESP_OK) {
        fail("unmount");
        return;
    }
    card=NULL;
    vol=(volume_t){.mode=vol.mode,.state="unmounted"};
}
static void mount_card(void) {
    unmount();
    if (card) return;
    sdspi_device_config_t slot=SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id=SPI2_HOST;
    slot.gpio_cs=PIN_SD_CS;
    sdmmc_host_t host=SDSPI_HOST_DEFAULT();
    host.slot=SPI2_HOST;
    host.max_freq_khz=10000;
    esp_vfs_fat_mount_config_t cfg={.max_files=1,.format_if_mount_failed=false};
    sdmmc_card_t *mounted=NULL;
    esp_err_t err=esp_vfs_fat_sdspi_mount(MOUNT,&host,&slot,&cfg,&mounted);
    if (err!=ESP_OK) {
        vol.state=err==ESP_ERR_TIMEOUT?"not_detected":"error";
        vol.error=esp_err_to_name(err);
        return;
    }
    card=mounted;
    vol.mounted=true;
    if (!space()) return;
    if (!directory(ROOT) || !directory(TMP) || !cleanup()) { fail("workspace"); return; }
    if (!probe()) { fail("verify"); return; }
    vol.state="ready";
    vol.writable=true;
    space();
}
void sd_card_boot(void) {
    uint8_t mode=0;
    if (persist(false,&mode) && mode<=STORAGE_MODE_SD) vol.mode=mode;
    mount_card();
    release();
}

static void maintenance(void *arg) {
    const char *action=arg;
    if (!strcmp(action,"unmount")) unmount();
    else if (!strcmp(action,"rescan")) mount_card();
    else if (!strcmp(action,"test")) { if (!probe()) fail("verify"); }
    else if (!cleanup()) fail("cleanup");
    release();
    vTaskDelete(NULL);
}
static int save_mode(const cJSON *args) {
    const char *mode=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args,"mode"));
    if (!mode || args->child->next) return 400;
    for (uint8_t i=0;i<3;i++) {
        if (strcmp(mode,modes[i])) continue;
        if (vol.mode!=i && !persist(true,&i)) return 500;
        vol.mode=i;
        return 200;
    }
    return 400;
}
int storage_command(const char *action,const cJSON *args) {
    if (!cJSON_IsObject(args)) return 400;
    if (!claim()) return 409;
    int code=400;
    if (!strcmp(action,"settings")) code=save_mode(args);
    else if (!args->child) {
        if (!vol.writable && strcmp(action,"rescan") && strcmp(action,"unmount")) code=409;
        else if (xTaskCreate(maintenance,"sd_admin",6144,(void *)action,5,NULL)==pdPASS) return 202;
        else code=503;
    }
    release();
    return code;
}

const char *storage_begin(void) {
    if (!claim()) return "busy";
    const char *why=storage_reason(vol.mode,vol.writable,vol.error);
    if (!why && !space()) why=vol.error;
    if (!why && f_open(&stream,AUDIO,FA_WRITE|FA_CREATE_NEW)!=FR_OK) {
        fail("open");
        why=vol.error;
    }
    if (why) { release(); return why; }
    opened=true;
    size=remaining=checksum=0;
    return NULL;
}
bool storage_write(const void *data,size_t bytes) {
    UINT n;
    if (bytes>STORAGE_AUDIO_MAX-size) return false;
    if (f_write(&stream,data,bytes,&n)!=FR_OK || n!=bytes) return fail("write");
    checksum=esp_crc32_le(checksum,data,bytes);
    size+=bytes;
    return true;
}
static bool close_stream(void) {
    if (!opened) return true;
    opened=false;
    return f_close(&stream)==FR_OK;
}
bool storage_verify(void *scratch,size_t cap,bool (*cancelled)(void)) {
    if (!close_stream() || f_open(&stream,AUDIO,FA_READ)!=FR_OK) return fail("reopen");
    opened=true;
    if (!size || f_size(&stream)!=size) return fail("length");
    uint32_t crc=0;
    remaining=size;
    while (remaining) {
        if (cancelled()) return false;
        int n=storage_read(scratch,cap);
        if (n<=0) return false;
        crc=esp_crc32_le(crc,scratch,n);
    }
    if (crc!=checksum || f_lseek(&stream,0)!=FR_OK) return fail("checksum");
    remaining=size;
    return true;
}
int storage_read(void *data,size_t bytes) {
    UINT count=bytes>remaining?remaining:bytes,n;
    if (!count) return 0;
    if (f_read(&stream,data,count,&n)!=FR_OK || n!=count) { fail("read"); return -1; }
    remaining-=n;
    return n;
}
bool storage_finish(void) {
    bool ok=close_stream();
    if (!remove_temp(AUDIO) || !ok) ok=fail("cleanup");
    release();
    return ok;
}
