#include "agent_io.h"
#include "device_push.h"
#include "standalone_mcp.h"
#include "voice_local.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdio.h>
#include "lwip/sockets.h"
#include <errno.h>

typedef struct { const char *name; unsigned seq; } item_t;
static QueueHandle_t events;
static atomic_bool active;

bool push_active(void) { return atomic_load(&active); }

void push_event(const char *type, unsigned seq) {
    if (!push_active()) return;
    item_t item = {type,seq};
    if (!xQueueSend(events,&item,0)) {
        item_t oldest;
        xQueueReceive(events,&oldest,0);
        xQueueSend(events,&item,0);
    }
}

static bool connected(int fd) {
    char byte;
    int n=recv(fd,&byte,1,MSG_DONTWAIT | MSG_PEEK);
    return n<0 && (errno==EAGAIN || errno==EWOULDBLOCK);
}

static void stream(void *arg) {
    httpd_req_t *req = arg;
    httpd_resp_set_type(req,"text/event-stream");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    int fd = httpd_req_to_sockfd(req);
    esp_err_t ok = httpd_resp_sendstr_chunk(req,"event: ready\ndata: {}\n\n");
    int idle = 0;
    while (ok == ESP_OK && standalone_mcp_listening()) {
        item_t item;
        if (!xQueueReceive(events,&item,pdMS_TO_TICKS(250))) {
            if (!connected(fd)) break;
            if (++idle >= 12) { ok = httpd_resp_sendstr_chunk(req,": keepalive\n\n"); idle=0; }
            continue;
        }
        idle=0;
        if (!strcmp(item.name,"voice_input")) {
            char payload[896];
            if (agent_message(item.seq,payload,sizeof payload)) {
                ok=httpd_resp_sendstr_chunk(req,"event: voice_input\ndata: ");
                if (ok==ESP_OK) ok=httpd_resp_sendstr_chunk(req,payload);
                if (ok==ESP_OK) ok=httpd_resp_sendstr_chunk(req,"\n\n");
            }
            continue;
        }
        char line[128];
        snprintf(line,sizeof line,"event: %s\ndata: {\"type\":\"%s\",\"seq\":%u}\n\n",
                 item.seq ? "input" : "voice",item.name,item.seq);
        ok = httpd_resp_sendstr_chunk(req,line);
    }
    httpd_handle_t server = req->handle;
    httpd_req_async_handler_complete(req);
    httpd_sess_trigger_close(server,fd);
    atomic_store(&active,false);
    vTaskDelete(NULL);
}

esp_err_t push_subscribe(httpd_req_t *req) {
    if (!events) events = xQueueCreate(16,sizeof(item_t));
    if (!events || push_active()) {
        httpd_resp_set_status(req,"503 Service Unavailable");
        return httpd_resp_sendstr(req,"Subscriber busy");
    }
    xQueueReset(events);
    httpd_req_t *copy = NULL;
    atomic_store(&active,true);
    if (!standalone_mcp_listening() || httpd_req_async_handler_begin(req,&copy)!=ESP_OK) {
        atomic_store(&active,false);
        return ESP_FAIL;
    }
    if (xTaskCreate(stream,"events",5120,copy,4,NULL)==pdPASS) return ESP_OK;
    httpd_req_async_handler_complete(copy);
    atomic_store(&active,false);
    return ESP_FAIL;
}
