#include "ble_server.h"
#include "queued_communication_service.h"
#include "elm327_handler.h"
#include "slcan_handler.h"
#include "can_transport.h"
#include "esp_log.h"
#include "esp_mac.h"
#include <cstdio>
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#include <memory>
namespace {
const ble_uuid16_t elmService=BLE_UUID16_INIT(0xffe0),elmCharacteristic=BLE_UUID16_INIT(0xffe1);
const ble_uuid128_t uartService=BLE_UUID128_INIT(0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x01,0x00,0x40,0x6e);
const ble_uuid128_t uartReceive=BLE_UUID128_INIT(0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x02,0x00,0x40,0x6e);
const ble_uuid128_t uartTransmit=BLE_UUID128_INIT(0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x03,0x00,0x40,0x6e);
uint16_t elmHandle,uartHandle;
uint8_t addressType;
std::string identifier;
ble_gatt_chr_def elmCharacteristics[2]{},uartCharacteristics[3]{};
ble_gatt_svc_def services[3]{};
struct Session {
    uint16_t connection;
    std::atomic<bool> closed{false},elmSubscribed{false},slcanSubscribed{false};
    QueuedCommunicationService elmBytes,slcanBytes;
    CommunicationHandler_ELM327 elm;
    CommunicationHandler_SLCAN slcan;
    explicit Session(uint16_t connection)
        :connection(connection),elm(elmBytes,can_bus().manager.CreateCANService(),
            [](uint32_t rate,bool listen){can_bus().select(rate,listen);},[]{return can_bus().elmStatus();},identifier),
         slcan(slcanBytes,can_bus().manager.CreateCANService(),[](uint32_t rate,bool listen){can_bus().select(rate,listen);}) {
        elmBytes.reset(true);slcanBytes.reset(true);
    }
};
std::mutex mutex;
std::shared_ptr<Session> current;
std::shared_ptr<Session> session() { std::lock_guard<std::mutex> lock(mutex);return current; }
int access(uint16_t connection,uint16_t,ble_gatt_access_ctxt *context,void *arg) {
    auto active=session();if(!active || active->connection!=connection || active->closed)return BLE_ATT_ERR_UNLIKELY;
    if(context->op==BLE_GATT_ACCESS_OP_READ_CHR)return 0;
    if(context->op!=BLE_GATT_ACCESS_OP_WRITE_CHR)return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    uint16_t length=OS_MBUF_PKTLEN(context->om);
    if(length>512)return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    uint8_t bytes[512];
    if(os_mbuf_copydata(context->om,0,length,bytes)!=0)return BLE_ATT_ERR_UNLIKELY;
    auto &transport=arg?active->slcanBytes:active->elmBytes;
    transport.input(bytes,length);
    return transport.failed()?BLE_ATT_ERR_INSUFFICIENT_RES:0;
}
int gapEvent(ble_gap_event *event,void *);
void advertise() {
    ble_hs_adv_fields fields{};
    fields.flags=BLE_HS_ADV_F_DISC_GEN|BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128=const_cast<ble_uuid128_t *>(&uartService);fields.num_uuids128=1;fields.uuids128_is_complete=1;
    fields.uuids16=const_cast<ble_uuid16_t *>(&elmService);fields.num_uuids16=1;fields.uuids16_is_complete=1;
    if(ble_gap_adv_set_fields(&fields)!=0)return;
    ble_hs_adv_fields response{};auto *name=ble_svc_gap_device_name();
    response.name=reinterpret_cast<const uint8_t *>(name);response.name_len=strlen(name);response.name_is_complete=1;
    if(ble_gap_adv_rsp_set_fields(&response)!=0)return;
    ble_gap_adv_params parameters{};parameters.conn_mode=BLE_GAP_CONN_MODE_UND;parameters.disc_mode=BLE_GAP_DISC_MODE_GEN;
    int rc=ble_gap_adv_start(addressType,nullptr,BLE_HS_FOREVER,&parameters,gapEvent,nullptr);
    if(rc)ESP_LOGW("ble","Advertising error %d",rc);
}
int gapEvent(ble_gap_event *event,void *) {
    switch(event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if(event->connect.status==0) {
            try {
                auto active=std::make_shared<Session>(event->connect.conn_handle);
                std::lock_guard<std::mutex> lock(mutex);current=std::move(active);
            } catch(...) {ble_gap_terminate(event->connect.conn_handle,BLE_ERR_REM_USER_CONN_TERM);}
        } else advertise();
        break;
    case BLE_GAP_EVENT_DISCONNECT: {
        {std::lock_guard<std::mutex> lock(mutex);if(current){current->closed=true;current->elmBytes.reset(false);current->slcanBytes.reset(false);}current.reset();}
        advertise();break;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE:advertise();break;
    case BLE_GAP_EVENT_SUBSCRIBE: {
        auto active=session();if(!active)break;
        if(event->subscribe.attr_handle==elmHandle)active->elmSubscribed=event->subscribe.cur_notify;
        if(event->subscribe.attr_handle==uartHandle)active->slcanSubscribed=event->subscribe.cur_notify;
        break;
    }
    default:break;
    }
    return 0;
}
void flush(const std::shared_ptr<Session> &active,QueuedCommunicationService &transport,uint16_t handle) {
    for(unsigned i=0;i<4 && !active->closed;++i) {
        size_t maximum=std::max(20,int(ble_att_mtu(active->connection))-3);
        auto bytes=transport.output(maximum,true);if(bytes.empty())break;
        auto *buffer=ble_hs_mbuf_from_flat(bytes.data(),bytes.size());
        if(!buffer){transport.retry(bytes);break;}
        int rc=ble_gatts_notify_custom(active->connection,handle,buffer);
        if(rc) {transport.retry(bytes);break;}
    }
}
void worker(void *) {
    for(;;) {
        auto active=session();
        if(active && !active->closed) {
            active->elmBytes.dispatch();active->slcanBytes.dispatch();
            active->elm.poll();active->slcan.poll();
            if(active->elmSubscribed)flush(active,active->elmBytes,elmHandle);
            if(active->slcanSubscribed)flush(active,active->slcanBytes,uartHandle);
            if(active->elmBytes.failed() || active->slcanBytes.failed())ble_gap_terminate(active->connection,BLE_ERR_REM_USER_CONN_TERM);
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
void host(void *) {nimble_port_run();nimble_port_freertos_deinit();}
}
void start_ble() {
    uint8_t mac[6];ESP_ERROR_CHECK(esp_efuse_mac_get_default(mac));
    char text[13];snprintf(text,sizeof(text),"%02X%02X%02X%02X%02X%02X",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    identifier=text;
    ESP_ERROR_CHECK(nimble_port_init());
    ble_svc_gap_init();ble_svc_gatt_init();
    if(ble_svc_gap_device_name_set("WiCAN-ECU-Flasher")!=0)abort();
    elmCharacteristics[0].uuid=&elmCharacteristic.u;elmCharacteristics[0].access_cb=access;
    elmCharacteristics[0].flags=BLE_GATT_CHR_F_READ|BLE_GATT_CHR_F_WRITE|BLE_GATT_CHR_F_WRITE_NO_RSP|BLE_GATT_CHR_F_NOTIFY;
    elmCharacteristics[0].val_handle=&elmHandle;
    uartCharacteristics[0].uuid=&uartReceive.u;uartCharacteristics[0].access_cb=access;
    uartCharacteristics[0].flags=BLE_GATT_CHR_F_WRITE|BLE_GATT_CHR_F_WRITE_NO_RSP;uartCharacteristics[0].arg=reinterpret_cast<void *>(1);
    uartCharacteristics[1].uuid=&uartTransmit.u;uartCharacteristics[1].access_cb=access;
    uartCharacteristics[1].flags=BLE_GATT_CHR_F_READ|BLE_GATT_CHR_F_NOTIFY;uartCharacteristics[1].val_handle=&uartHandle;
    services[0].type=BLE_GATT_SVC_TYPE_PRIMARY;services[0].uuid=&elmService.u;services[0].characteristics=elmCharacteristics;
    services[1].type=BLE_GATT_SVC_TYPE_PRIMARY;services[1].uuid=&uartService.u;services[1].characteristics=uartCharacteristics;
    if(ble_gatts_count_cfg(services)!=0 || ble_gatts_add_svcs(services)!=0)abort();
    ble_hs_cfg.sync_cb=[] {if(ble_hs_util_ensure_addr(0)==0 && ble_hs_id_infer_auto(0,&addressType)==0)advertise();};
    nimble_port_freertos_init(host);
    if(xTaskCreate(worker,"ble-protocols",8192,nullptr,4,nullptr)!=pdPASS)throw std::runtime_error("cannot start BLE protocol task");
    ESP_LOGI("ble","BLE ELM327 (FFE0/FFE1) and SLCAN (Nordic UART) enabled");
}
