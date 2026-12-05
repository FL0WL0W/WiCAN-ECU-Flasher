#include "network.h"
#include "station_network.h"
#include "ap_alias.h"
#include "dhcpserver/dhcpserver.h"
#include "network_config.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "esp_log.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "lwip/ip4_addr.h"
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
namespace {
NetworkConfig settings;
esp_netif_t *ap = nullptr, *station = nullptr;
std::mutex mutex;
using JSON = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
void check(esp_err_t err) { if (err != ESP_OK) throw std::runtime_error(esp_err_to_name(err)); }
std::string stored(nvs_handle_t handle, const char *key, const std::string &fallback) {
    size_t size = 0;
    auto err = nvs_get_str(handle, key, nullptr, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) return fallback;
    check(err);
    std::string result(size, '\0'); check(nvs_get_str(handle, key, result.data(), &size));
    result.resize(size ? size - 1 : 0); return result;
}
void field(cJSON *json, const char *key, std::string &value) {
    auto *item = cJSON_GetObjectItemCaseSensitive(json, key);
    if (!item) return;
    if (!cJSON_IsString(item)) throw std::invalid_argument(std::string(key) + " must be a string");
    value = item->valuestring;
}
void interfaceFields(cJSON *json, NetworkConfig &config) {
    auto *interfaces=cJSON_GetObjectItemCaseSensitive(json,"stationInterfaces");if(!interfaces)return;
    if(!cJSON_IsObject(interfaces))throw std::invalid_argument("stationInterfaces must be an object");
    const char *names[]={"flasher","efigenie"};
    for(size_t i=0;i<2;++i) {
        auto *object=cJSON_GetObjectItemCaseSensitive(interfaces,names[i]);if(!object)continue;
        if(!cJSON_IsObject(object))throw std::invalid_argument("interface settings must be an object");
        auto &value=config.stationInterfaces[i];
        field(object,"mode",value.mode);field(object,"ipAddress",value.ipAddress);field(object,"subnetMask",value.subnetMask);
        field(object,"gateway",value.gateway);field(object,"dns",value.dns);
        auto *gateway=cJSON_GetObjectItemCaseSensitive(object,"defaultGateway");
        if(gateway) {if(!cJSON_IsBool(gateway))throw std::invalid_argument("defaultGateway must be boolean");value.defaultGateway=cJSON_IsTrue(gateway);}
    }
}
cJSON *interfaceJSON(cJSON *json,const NetworkConfig &config) {
    auto *interfaces=cJSON_AddObjectToObject(json,"stationInterfaces");const char *names[]={"flasher","efigenie"};
    for(size_t i=0;i<2;++i) {
        auto *object=cJSON_AddObjectToObject(interfaces,names[i]);const auto &value=config.stationInterfaces[i];
        cJSON_AddStringToObject(object,"mode",value.mode.c_str());cJSON_AddStringToObject(object,"ipAddress",value.ipAddress.c_str());
        cJSON_AddStringToObject(object,"subnetMask",value.subnetMask.c_str());cJSON_AddStringToObject(object,"gateway",value.gateway.c_str());
        cJSON_AddStringToObject(object,"dns",value.dns.c_str());cJSON_AddBoolToObject(object,"defaultGateway",value.defaultGateway);
    }
    return interfaces;
}
void event(void *, esp_event_base_t base, int32_t id, void *) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) start_ap_alias(ap);
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STOP) stop_ap_alias();
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) connect_station_network();
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) disconnect_station_network();
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED))
        (void)esp_wifi_connect();
}
}
void start_network() {
    settings.apSsid = CONFIG_FLASHER_WIFI_SSID;
    settings.apPassword = CONFIG_FLASHER_WIFI_PASSWORD;
    nvs_handle_t handle;
    auto nvsResult = nvs_open("wifi_config", NVS_READONLY, &handle);
    std::string saved;
    if (nvsResult != ESP_ERR_NVS_NOT_FOUND) {
    check(nvsResult);
    settings.apSsid = stored(handle, "ssid", settings.apSsid);
    settings.apPassword = stored(handle, "password", settings.apPassword);
    saved = stored(handle, "network", ""); nvs_close(handle);
    }
    if (!saved.empty()) {
        JSON json(cJSON_Parse(saved.c_str()), cJSON_Delete);
        if (!json) throw std::runtime_error("invalid saved Wi-Fi configuration");
        field(json.get(), "mode", settings.mode); field(json.get(), "apSsid", settings.apSsid);
        field(json.get(), "apPassword", settings.apPassword); field(json.get(), "stationSsid", settings.stationSsid);
        field(json.get(), "stationPassword", settings.stationPassword);
        interfaceFields(json.get(),settings);
    }
    settings.validate();
    check(esp_netif_init()); check(esp_event_loop_create_default());
    // Both interfaces exist so mode changes only need a restart, not a reflash.
    ap = esp_netif_create_default_wifi_ap();
    esp_netif_inherent_config_t stationConfig=ESP_NETIF_INHERENT_DEFAULT_WIFI_STA();
    stationConfig.flags=static_cast<esp_netif_flags_t>(stationConfig.flags & ~ESP_NETIF_DHCP_CLIENT);
    station=esp_netif_create_wifi(WIFI_IF_STA,&stationConfig);
    check(esp_wifi_set_default_wifi_sta_handlers());
    if (!ap || !station) throw std::runtime_error("cannot create Wi-Fi interfaces");
    configure_station_network(station,settings.stationInterfaces);
    // A local-only AP must not steal a phone's cellular default route or DNS.
    // IP changes require STOPPED; start() below returns a down interface to
    // INIT so ESP-NETIF can start DHCP automatically when the AP comes up.
    (void)esp_netif_dhcps_stop(ap);
    esp_netif_ip_info_t info{};
    IP4_ADDR(&info.ip, 192,168,80,1); IP4_ADDR(&info.netmask,255,255,255,0); info.gw.addr = 0;
    check(esp_netif_set_ip_info(ap, &info));
    // CONFIG_LWIP_DHCPS_ADD_DNS must also be disabled: it advertises the AP
    // as a fallback DNS server even when this per-interface offer is off.
    uint8_t offer = 0;
    check(esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &offer, sizeof(offer)));
    check(esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer)));
    dhcps_lease_t lease{};lease.enable=true;
    IP4_ADDR(&lease.start_ip,192,168,80,100);IP4_ADDR(&lease.end_ip,192,168,80,199);
    check(esp_netif_dhcps_option(ap,ESP_NETIF_OP_SET,ESP_NETIF_REQUESTED_IP_ADDRESS,&lease,sizeof(lease)));
    check(esp_netif_dhcps_start(ap));
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT(); check(esp_wifi_init(&init));
    check(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event, nullptr));
    check(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    auto mode = settings.mode == "ap" ? WIFI_MODE_AP : settings.mode == "station" ? WIFI_MODE_STA : WIFI_MODE_APSTA;
    check(esp_wifi_set_mode(mode));
    if (mode != WIFI_MODE_STA) {
        wifi_config_t config{};
        memcpy(config.ap.ssid, settings.apSsid.data(), settings.apSsid.size());
        memcpy(config.ap.password, settings.apPassword.data(), settings.apPassword.size());
        config.ap.ssid_len = settings.apSsid.size(); config.ap.max_connection = 4;
        config.ap.authmode = settings.apPassword.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
        check(esp_wifi_set_config(WIFI_IF_AP, &config));
    }
    if (mode != WIFI_MODE_AP) {
        wifi_config_t config{};
        memcpy(config.sta.ssid, settings.stationSsid.data(), settings.stationSsid.size());
        memcpy(config.sta.password, settings.stationPassword.data(), settings.stationPassword.size());
        check(esp_wifi_set_config(WIFI_IF_STA, &config));
    }
    check(esp_wifi_start());
    ESP_LOGI("network", "Wi-Fi mode %s; local AP has no gateway or DNS offer", settings.mode.c_str());
}
cJSON *network_status() {
    std::lock_guard<std::mutex> lock(mutex);
    auto *json = cJSON_CreateObject();
    cJSON_AddStringToObject(json,"mode",settings.mode.c_str());
    cJSON_AddStringToObject(json,"apSsid",settings.apSsid.c_str());
    cJSON_AddBoolToObject(json,"apPasswordSet",!settings.apPassword.empty());
    cJSON_AddStringToObject(json,"stationSsid",settings.stationSsid.c_str());
    cJSON_AddBoolToObject(json,"stationPasswordSet",!settings.stationPassword.empty());
    wifi_ap_record_t record{};
    cJSON_AddBoolToObject(json,"stationConnected",esp_wifi_sta_get_ap_info(&record)==ESP_OK);
    auto statuses=station_network_status();
    cJSON_AddStringToObject(json,"stationIp",format_ipv4(statuses[0].address).c_str());
    cJSON_AddStringToObject(json,"secondaryStationIp",format_ipv4(statuses[1].address).c_str());
    auto *interfaces=interfaceJSON(json,settings);const char *names[]={"flasher","efigenie"};
    for(size_t i=0;i<2;++i) {
        auto *current=cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(interfaces,names[i]),"current");const auto &state=statuses[i];
        cJSON_AddStringToObject(current,"ipAddress",format_ipv4(state.address).c_str());
        cJSON_AddStringToObject(current,"subnetMask",format_ipv4(state.mask).c_str());
        cJSON_AddStringToObject(current,"gateway",format_ipv4(state.gateway).c_str());
        cJSON_AddStringToObject(current,"dns",format_ipv4(state.dns).c_str());
        cJSON_AddStringToObject(current,"dhcpState",state.dhcpState.c_str());
    }
    cJSON_AddStringToObject(json,"apIp","192.168.80.1");
    cJSON_AddStringToObject(json,"secondaryApIp","192.168.80.2");
    return json;
}
void save_network(cJSON *json) {
    if (!cJSON_IsObject(json)) throw std::invalid_argument("expected a JSON object");
    std::lock_guard<std::mutex> lock(mutex);
    auto next = settings;
    field(json,"mode",next.mode); field(json,"apSsid",next.apSsid); field(json,"apPassword",next.apPassword);
    field(json,"stationSsid",next.stationSsid); field(json,"stationPassword",next.stationPassword);
    interfaceFields(json,next);
    next.validate();
    JSON stored(cJSON_CreateObject(),cJSON_Delete);
    cJSON_AddStringToObject(stored.get(),"mode",next.mode.c_str());
    cJSON_AddStringToObject(stored.get(),"apSsid",next.apSsid.c_str());
    cJSON_AddStringToObject(stored.get(),"apPassword",next.apPassword.c_str());
    cJSON_AddStringToObject(stored.get(),"stationSsid",next.stationSsid.c_str());
    cJSON_AddStringToObject(stored.get(),"stationPassword",next.stationPassword.c_str());
    interfaceJSON(stored.get(),next);
    std::unique_ptr<char, decltype(&cJSON_free)> text(cJSON_PrintUnformatted(stored.get()), cJSON_free);
    if (!text) throw std::bad_alloc();
    nvs_handle_t handle; check(nvs_open("wifi_config",NVS_READWRITE,&handle));
    auto err=nvs_set_str(handle,"network",text.get());
    if (err==ESP_OK) err=nvs_commit(handle);
    nvs_close(handle); check(err); settings=std::move(next);
}
