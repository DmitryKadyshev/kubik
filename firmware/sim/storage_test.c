// Production storage policy and file lifecycle on a temporary POSIX volume.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#include "storage_sd.h"
#include "storage_mode.h"

typedef unsigned UINT,DWORD;
typedef int esp_err_t,nvs_handle_t,FRESULT,portMUX_TYPE;
typedef struct { unsigned csize,fs_type,n_fatent; } FATFS;
typedef FILE *FIL;
typedef struct { struct { unsigned sector_size; } csd; } sdmmc_card_t;
typedef struct { int host_id,gpio_cs; } sdspi_device_config_t;
typedef struct { int slot,max_freq_khz; } sdmmc_host_t;
typedef struct { int max_files; bool format_if_mount_failed; } esp_vfs_fat_mount_config_t;
enum {ESP_OK=0,ESP_FAIL=-1,ESP_ERR_TIMEOUT=2,NVS_READONLY,NVS_READWRITE,
      FR_OK=0,FR_NO_FILE,FR_EXIST,FA_CREATE_NEW=4,FA_WRITE=8,FA_READ=16,
      FS_FAT32=32,FS_FAT16=16,SPI2_HOST=2,PIN_SD_CS=6,pdPASS=1};
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) ((void)(p))
#define portEXIT_CRITICAL(p) ((void)(p))
#define SDSPI_DEVICE_CONFIG_DEFAULT() {0}
#define SDSPI_HOST_DEFAULT() {0}
#define app_nvs_lock() 0
#define app_nvs_ready_locked() true
#define app_nvs_unlock()
#define nvs_open(a,b,c) (*(c)=1,0)
#define nvs_close(n) ((void)n)
#define nvs_commit(n) 0
static uint8_t saved;
#define nvs_set_u8(n,k,v) (saved=(v),0)
#define nvs_get_u8(n,k,v) (*(v)=saved,0)
#define esp_err_to_name(e) "mount_failed"
#define esp_vfs_fat_sdcard_unmount(m,c) 0
#define vTaskDelete(p)
#define xTaskCreate(fn,n,z,a,p,t) (fn(a),pdPASS)
static int mount_error;
static unsigned free_count=900000;
static sdmmc_card_t test_card={{512}};
static bool bad_write,bad_read,cancel;
static int esp_vfs_fat_sdspi_mount(const char *base,sdmmc_host_t *h,sdspi_device_config_t *s,
                                   esp_vfs_fat_mount_config_t *config,sdmmc_card_t **out) {
    assert(base && h->slot==SPI2_HOST && s->gpio_cs==PIN_SD_CS && !config->format_if_mount_failed);
    *out=&test_card;
    return mount_error;
}
static FATFS mock_fs={64,FS_FAT32,1000002};
#define f_getfree(p,n,fs) (*(n)=free_count,*(fs)=&mock_fs,0)
#define f_mkdir(p) (mkdir((p)+3,0700)?FR_EXIST:FR_OK)
#define f_stat(p,b) (access((p)+3,F_OK)?FR_NO_FILE:FR_OK)
#define f_unlink(p) (unlink((p)+3)?FR_NO_FILE:FR_OK)
static int f_open(FIL *f,const char *path,int mode) {
    *f=fopen(path+3,mode==FA_READ?"rb":"wbx");
    return *f?FR_OK:FR_NO_FILE;
}
#define f_close(f) fclose(*(f))
static unsigned f_size(FIL *f) {
    struct stat s;
    assert(fstat(fileno(*f),&s)==0);
    return s.st_size;
}
#define f_lseek(f,n) fseek(*(f),n,SEEK_SET)
#define f_write(f,d,b,n) (bad_write?1:(*(n)=fwrite(d,1,b,*(f)),0))
#define f_read(f,d,b,n) (bad_read?1:(*(n)=fread(d,1,b,*(f)),0))
static uint32_t esp_crc32_le(uint32_t crc,const void *ptr,unsigned n) {
    const uint8_t *p=ptr;
    while (n--) crc=crc*33+*p++;
    return crc;
}
/* PRODUCTION_STORAGE */
static bool stopped(void) { return cancel; }
static void check_modes(cJSON *empty) {
    cJSON *args=cJSON_Parse("{\"mode\":\"ram\"}");
    assert(storage_command("settings",args)==200 && saved==STORAGE_MODE_RAM);
    assert(!strcmp(storage_begin(),"ram_selected"));
    cJSON_Delete(args);
    args=cJSON_Parse("{\"mode\":\"sd\"}");
    assert(storage_command("settings",args)==200);
    cJSON_Delete(args);
    assert(storage_command("settings",empty)==400);
    assert(storage_command("unmount",empty)==202 && storage_begin());
    assert(storage_command("rescan",empty)==202 && vol.writable);
}
static void check_audio(cJSON *empty) {
    char buf[16]={0};
    assert(!storage_begin() && storage_write("abcd",4));
    assert(storage_command("unmount",empty)==409 && storage_command("test",empty)==409);
    assert(storage_verify(buf,2,stopped));
    assert(storage_read(buf,16)==4 && !memcmp(buf,"abcd",4));
    assert(storage_read(buf,16)==0 && storage_finish() && access(AUDIO+3,F_OK));
    assert(!storage_begin() && storage_write("abcd",4));
    cancel=true;
    assert(!storage_verify(buf,4,stopped) && storage_finish() && access(AUDIO+3,F_OK));
    cancel=false;
}
static void check_failures(cJSON *empty) {
    char buf[16]={0};
    assert(!storage_begin() && storage_write("abcd",4));
    checksum^=1;
    assert(!storage_verify(buf,4,stopped));
    assert(storage_finish() && storage_begin());
    assert(storage_command("rescan",empty)==202);
    assert(!storage_begin());
    bad_write=true;
    assert(!storage_write(buf,4) && storage_finish() && storage_begin());
    bad_write=false;
    assert(storage_command("rescan",empty)==202);
    assert(!storage_begin() && storage_write(buf,4) && storage_verify(buf,4,stopped));
    bad_read=true;
    assert(storage_read(buf,4)<0 && storage_finish() && storage_begin());
    bad_read=false;
}
#include "storage_pcm_test.h"
/* PRODUCTION_VOICE */
int main(void) {
    cJSON *empty=cJSON_CreateObject();
    mount_error=ESP_ERR_TIMEOUT;
    sd_card_boot();
    assert(storage_begin() && !card);
    mount_error=ESP_FAIL;
    assert(storage_command("rescan",empty)==202 && !vol.writable);
    mount_error=0;
    free_count=1;
    assert(storage_command("rescan",empty)==202 && storage_begin());
    free_count=900000;
    assert(storage_command("rescan",empty)==202 && vol.writable);
    assert(vol.capacity==32768000000ULL && vol.available==29491200000ULL);
    check_modes(empty);
    check_audio(empty);
    check_failures(empty);
    assert(storage_command("rescan",empty)==202);
    assert(!storage_begin() && storage_write("12",2) && close_stream());
    release(); // loss of power before unlink
    sd_card_boot();
    assert(access(AUDIO+3,F_OK) && vol.writable);
    check_network_failure(false);
    check_network_failure(true);
    check_request(8192,true,true);
    check_request(8193,true,false);
    bad_write=true;
    check_request(48000,true,false);
    bad_write=false;
    check_request(48000,false,true);
    assert(unlink(OWNER+3)==0);
    FILE *user=fopen(AUDIO+3,"wbx");
    assert(user && fputs("unrelated",user)>0 && fclose(user)==0);
    sd_card_boot();
    assert(!vol.writable && access(AUDIO+3,F_OK)==0);
    cJSON_Delete(empty);
    puts("Storage: mount, missing, low space, mode, lease, CRC, cancellation, I/O errors, cleanup passed");
}
