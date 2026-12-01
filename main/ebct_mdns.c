/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Project module "mdns": announces the web interface as http://<host>.local/
 * so the device can be found without knowing its IP address.
 */

#include <string.h>

#include "eng_core.h"
#include "eng_network.h"
#include "esp_log.h"
#include "mdns.h"

static const char *TAG = "ebct_mdns";
static char announced[33];

static void announce(void)
{
    eng_network_status_t network;
    eng_network_get_status(&network);
    const char *host = network.hostname[0] ? network.hostname : network.ap_ssid;
    if (host[0] == '\0' || strcmp(host, announced) == 0) {
        return;
    }
    if (mdns_hostname_set(host) != ESP_OK) {
        return;
    }
    mdns_service_remove_all();
    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    strlcpy(announced, host, sizeof(announced));
    ESP_LOGI(TAG, "Web interface: http://%s.local/", host);
}

static void on_network(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == ENG_NETWORK_EVENT_CONNECTED || id == ENG_NETWORK_EVENT_AP_STARTED) {
        announce();
    }
}

static esp_err_t mdns_start(void)
{
    esp_err_t err = mdns_init();
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_register(ENG_NETWORK_EVENT, ESP_EVENT_ANY_ID, on_network, NULL);
    if (err == ESP_OK) {
        announce();
    }
    return err;
}

static void mdns_describe(eng_status_t *status)
{
    if (announced[0]) {
        eng_status_add(status, "Address", "http://%s.local/", announced);
    }
}

static const char *const deps[] = {"network", NULL};

static eng_module_t mdns_module = {
    .name = "mdns",
    .title = "Local name (mDNS)",
    .depends = deps,
    .start = mdns_start,
    .describe = mdns_describe,
    .can_disable = true,
};
ENG_MODULE_REGISTER(mdns_module);
