#include "../main/api.cpp"
#include <iostream>
#include <functional>

namespace fake {
int64_t now=0;
uint32_t rate=0, counter=0;
unsigned installs=0;
bool running=false, failInstall=false, respond=true, negative=false;
std::deque<twai_message_t> rx;
std::vector<twai_message_t> tx;
std::vector<int64_t> times;
std::function<void(const twai_message_t&)> onTransmit;
void enqueue(std::initializer_list<uint8_t> data) {
    twai_message_t m{}; m.identifier=0x7E8; m.data_length_code=data.size();
    std::copy(data.begin(),data.end(),m.data); rx.push_back(m);
}
}
int64_t esp_timer_get_time() { return fake::now; }
void vTaskDelay(unsigned ms) { fake::now+=ms*1000; }
void esp_rom_delay_us(unsigned us) { fake::now+=us; }
uint32_t esp_random() { return ++fake::counter; }
int twai_stop() { fake::running=false; return 0; }
int twai_driver_uninstall() { fake::rate=0; fake::rx.clear(); return 0; }
int twai_driver_install(const twai_general_config_t*,const twai_timing_config_t*t,const twai_filter_config_t*) {
    if(fake::failInstall)return -1; fake::rate=t->baud; ++fake::installs; return 0;
}
int twai_start() { fake::running=true; return 0; }
int twai_get_status_info(twai_status_info_t*s) { s->state=fake::running?TWAI_STATE_RUNNING:0; s->msgs_to_tx=0; return 0; }
int twai_clear_receive_queue() { fake::rx.clear(); return 0; }
int twai_transmit(const twai_message_t*m,unsigned) {
    fake::tx.push_back(*m); fake::times.push_back(fake::now);
    if(fake::onTransmit)fake::onTransmit(*m);
    else if(fake::respond && (m->data[0]>>4)==0) {
        if(fake::negative)fake::enqueue({3,0x7f,m->data[1],0x22});
        else fake::enqueue({2,uint8_t(m->data[1]+0x40),m->data[2]});
    }
    return 0;
}
int twai_receive(twai_message_t*m,unsigned wait) {
    if(fake::rx.empty()) { vTaskDelay(wait); return ESP_ERR_TIMEOUT; }
    *m=fake::rx.front(); fake::rx.pop_front(); return 0;
}
httpd_req_t request(const std::string &uri,const std::string &data="{}",int method=HTTP_POST) {
    httpd_req_t r{uri.c_str(),method,data.size(),data};
    handler(&r); return r;
}
JSON response(const httpd_req_t&r) { return JSON(cJSON_Parse(r.output.c_str()),cJSON_Delete); }
std::string opened(uint32_t rate=500000) {
    auto r=request("/api/open",std::string("{\"type\":\"E78\",\"baudRate\":")+std::to_string(rate)+",\"responseTimeoutMs\":5}");
    assert(r.status=="201 Created"); auto j=response(r);
    return cJSON_GetObjectItem(j.get(),"instanceId")->valuestring;
}
int main() {
    auto first=opened(); auto second=opened(250000);
    assert(fake::rate==250000);
    auto call=[&](const std::string&id,const std::string &method,const std::string &data="{}") {
        return request("/api/instances/"+id+"/"+method,data);
    };
    auto r=call(first,"uds/TesterPresent");
    assert(r.status=="200 OK" && fake::rate==500000);
    auto installs=fake::installs;
    call(first,"uds/TesterPresent"); assert(fake::installs==installs);
    call(second,"uds/TesterPresent"); assert(fake::rate==250000);
    fake::negative=true;
    assert(call(first,"uds/TesterPresent").status=="422 Unprocessable Entity");
    fake::negative=false; fake::respond=false;
    assert(call(first,"uds/TesterPresent").status=="504 Gateway Timeout");
    fake::respond=true;
    for(int i=0;i<6;++i)opened();
    assert(instances.size()==8);
    call(first,"uds/TesterPresent"); // use does not change creation order
    auto invalid=request("/api/open","{\"type\":\"bad\",\"baudRate\":500000}");
    assert(invalid.status=="400 Bad Request" && instances.front()->id==first);
    opened(); assert(instances.size()==8 && instances.front()->id==second);
    assert(call(first,"uds/TesterPresent").status=="404 Not Found");
    auto count=instances.size(); fake::failInstall=true;
    assert(request("/api/open","{\"type\":\"E92\",\"baudRate\":125000}").status=="500 Internal Server Error");
    fake::failInstall=false; assert(instances.size()==count);
    assert(call(second,"uds/TesterPresent").status=="200 OK");
    assert(call(second,"ecu/Disconnect").status=="501 Not Implemented");
    assert(call(second,"ecu/ReadMemory","{\"address\":-1,\"length\":16}").status=="400 Bad Request");
    assert(call(second,"ecu/WriteMemory","{\"address\":0,\"data\":\"abc\"}").status=="400 Bad Request");
    assert(call(second,"uds/ECUReset","{\"resetType\":256}").status=="400 Bad Request");
    assert(call(second,"uds/TesterPresent","{\"suppressPositiveResponse\":1}").status=="400 Bad Request");
    assert(call(second,"uds/Unknown").status=="404 Not Found");
    assert(request("/api/open","{\"type\":\"E78\",\"baudRate\":123}").status=="400 Bad Request");
    assert(request("/api/open","{} garbage").status=="400 Bad Request");
    assert(request("/api/open",std::string(maxBody+1,'x')).status=="413 Payload Too Large");
    assert(filePath("/assets/app.js")=="/mm/assets/app.js");
    for(auto uri:{"/../a","/%2e%2e/a","/%2fsecret","/%00","/%252e%252e/a","/a\\b"}) {
        bool rejected=false; try{filePath(uri);}catch(const APIError&){rejected=true;} assert(rejected);
    }
    auto json=JSON(cJSON_Parse("{\"address\":\"18446744073709551615\"}"),cJSON_Delete);
    assert(Args{json.get()}.u64("address")==UINT64_MAX);
    // Constructor CAN IDs are retained and used for both transmission/filtering.
    auto custom=request("/api/open", R"({"type":"E92","baudRate":125000,"txId":"0x700","rxId":"0x708","responseTimeoutMs":5})");
    auto customJson=response(custom);
    std::string customId=cJSON_GetObjectItem(customJson.get(),"instanceId")->valuestring;
    assert(cJSON_GetObjectItem(customJson.get(),"txId")->valueint==0x700);
    assert(cJSON_GetObjectItem(customJson.get(),"rxId")->valueint==0x708);
    assert(call(customId,"uds/TesterPresent").status=="504 Gateway Timeout"); // wrong RX ID ignored
    assert(fake::tx.back().identifier==0x700);
    fake::onTransmit=[](const twai_message_t&m) {
        twai_message_t reply{}; reply.identifier=0x708; reply.data_length_code=3;
        reply.data[0]=2; reply.data[1]=m.data[1]+0x40; reply.data[2]=m.data[2]; fake::rx.push_back(reply);
    };
    assert(call(customId,"uds/TesterPresent").status=="200 OK");
    fake::onTransmit=[](const twai_message_t&m) {
        if(m.data[1]==0x34)fake::enqueue({4,0x74,0x20,0x01,0x00});
        else fake::enqueue({2,uint8_t(m.data[1]+0x40),m.data[2]});
    };
    // Use a still-live default-ID session after opening the custom one.
    auto transferId=instances[1]->id;
    assert(call(transferId,"uds/RequestDownload",R"({"address":0,"size":16,"addressLength":1,"sizeLength":1})").status=="200 OK");
    auto blockLength=response(call(transferId,"uds/MaximumBlockLength"));
    assert(cJSON_GetObjectItem(blockLength.get(),"value")->valueint==256);
    auto compression=response(call(transferId,"uds/UsesLZ4Compression"));
    assert(cJSON_IsTrue(cJSON_GetObjectItem(compression.get(),"value")));
    auto otherCompression=response(call(customId,"uds/UsesLZ4Compression"));
    assert(cJSON_IsFalse(cJSON_GetObjectItem(otherCompression.get(),"value")));
    assert(call(transferId,"uds/RequestTransferExit").status=="200 OK");
    compression=response(call(transferId,"uds/UsesLZ4Compression"));
    assert(cJSON_IsFalse(cJSON_GetObjectItem(compression.get(),"value")));
    fake::onTransmit={};
    second=transferId;
    assert(request("/api/close","{\"instanceId\":\""+second+"\"}").status=="200 OK");
    assert(call(second,"uds/TesterPresent").status=="404 Not Found");
    instances.clear(); bus.stop();

    // Exercise actual ISO-TP code: receive segmentation, sequence checking,
    // flow control, block size, STmin, and 4-bit sequence rollover.
    CANBus b; b.select(500000); CANTransport t(b,0x7e8,0x7e0,false);
    std::vector<uint8_t> received;
    t.RegisterReceiveCallBack([&](auto*,const void*p,size_t n){received.assign((const uint8_t*)p,(const uint8_t*)p+n);return n;});
    fake::respond=false;
    fake::enqueue({0x10,10,1,2,3,4,5,6}); fake::enqueue({0x21,7,8,9,10});
    t.delay(1); assert(received==std::vector<uint8_t>({1,2,3,4,5,6,7,8,9,10}));
    received.clear();
    fake::enqueue({0x10,10,1,2,3,4,5,6}); fake::enqueue({0x22,7,8,9,10});
    t.delay(1); assert(received.empty());
    fake::tx.clear();fake::times.clear();
    unsigned consecutive=0;
    fake::onTransmit=[&](const twai_message_t&m){
        if((m.data[0]>>4)==1 || ((m.data[0]>>4)==2 && ++consecutive%2==0))fake::enqueue({0x30,2,2});
    };
    std::vector<uint8_t> data(140,0x55); t.Send(data.data(),data.size());
    assert(t.failure.empty() && fake::tx.size()==21);
    for(size_t i=1;i<fake::tx.size();++i) {
        assert(fake::tx[i].data[0]==(0x20|(i&15)));
        assert(fake::times[i]-fake::times[i-1]>=2000);
    }
    fake::onTransmit={}; fake::rx.clear();
    t.Send(data.data(),data.size()); assert(!t.failure.empty());
    b.stop(); std::cout<<"API lifecycle, baud switching, validation, and ISO-TP checks passed\n";
}
