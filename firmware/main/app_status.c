#include "standalone_mcp.h"
#include "app_status.h"
#include "app_internal.h"
#include "app_lab.h"
#include "wifi.h"
#include "version.h"
#include <stdio.h>
#include <string.h>

static void snapshot(device_status_t *status) {
    wifi_status(status);
    status->agent = standalone_mcp_listening() && status->connected;
    snprintf(status->name, sizeof status->name, "%s", g_settings.name);
    snprintf(status->firmware, sizeof status->firmware, "%s", KUBIK_FW_VERSION);
    if (status->agent) {
        snprintf(status->route, sizeof status->route, "wifi");
        snprintf(status->url, sizeof status->url, "http://%s:8080/mcp", status->ip);
    }
}
void app_status_refresh(void) {
    static int64_t next;
    if (!g_face.status.open || app_lab_active() || now_ms() < next) return;
    next = now_ms() + 1000;
    device_status_t status = {0}; snapshot(&status);
    face_lock();
    status.open = g_face.status.open; status.page = g_face.status.page;
    status.drag_x = g_face.status.drag_x; status.drag_y = g_face.status.drag_y;
    status.dragged = g_face.status.dragged; status.enter = g_face.status.enter;
    g_face.status = status;
    face_unlock();
}
void app_status_open(void) {
    device_status_t status = {.open = true}; snapshot(&status);
    face_lock(); g_face.status = status; face_unlock();
}
void app_status_info(status_json_t *info) {
    device_status_t status = {0}; snapshot(&status);
    status_json_string(info, "device_name", status.name);
    status_json_string(info, "wifi_ip", status.ip);
    status_json_string(info, "wifi_gateway", status.gateway);
    status_json_string(info, "wifi_dns", status.dns);
    status_json_string(info, "wifi_mac", status.mac);
    status_json_string(info, "dhcp_hostname", status.hostname);
    face_lock();
    status_json_bool(info, "status_open", g_face.status.open);
    status_json_integer(info, "status_page", g_face.status.page);
    face_unlock();
}
