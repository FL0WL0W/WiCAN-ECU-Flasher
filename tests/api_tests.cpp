#include "../main/api.cpp"
#include <iostream>
#include "slcan_handler.h"
#include "LZ4.h"
#include <functional>

namespace fake {
int64_t now=0;
uint32_t rate=0, counter=0;
unsigned installs=0, pendingTx=0, idleWaits=0;
bool queuedTx=false;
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
int twai_get_status_info(twai_status_info_t*s) { s->state=fake::running?TWAI_STATE_RUNNING:0; s->msgs_to_tx=fake::pendingTx; return 0; }
int twai_clear_receive_queue() { fake::rx.clear(); return 0; }
int twai_transmit(const twai_message_t*m,unsigned) {
    if(fake::queuedTx)++fake::pendingTx;
    fake::tx.push_back(*m); fake::times.push_back(fake::now);
    if(fake::onTransmit)fake::onTransmit(*m);
    else if(fake::respond && (m->data[0]>>4)==0) {
        if(fake::negative)fake::enqueue({3,0x7f,m->data[1],0x22});
        else fake::enqueue({2,uint8_t(m->data[1]+0x40),m->data[2]});
    }
    return 0;
}
int twai_read_alerts(uint32_t *alerts,unsigned) {
    ++fake::idleWaits; fake::now += fake::pendingTx * 200; fake::pendingTx=0;
    *alerts=TWAI_ALERT_TX_IDLE; return 0;
}
int twai_receive(twai_message_t*m,unsigned wait) {
    if(fake::rx.empty()) { vTaskDelay(wait); return ESP_ERR_TIMEOUT; }
    *m=fake::rx.front(); fake::rx.pop_front(); return 0;
}
httpd_req_t request(const std::string &uri,const std::string &data="{}",int method=HTTP_POST) {
    httpd_req_t r{uri.c_str(),method,data.size(),data};
    handler(&r); return r;
}
httpd_req_t binaryRequestTest(const std::string &uri,const std::string &data) {
    httpd_req_t r{uri.c_str(),HTTP_POST,data.size(),data};
    r.contentType="application/octet-stream"; r.receiveCap=3; handler(&r); return r;
}
JSON response(const httpd_req_t&r) { return JSON(cJSON_Parse(r.output.c_str()),cJSON_Delete); }
std::string opened(uint32_t rate=500000) {
    auto r=request("/api/open",std::string("{\"type\":\"E78\",\"baudRate\":")+std::to_string(rate)+",\"responseTimeoutMs\":5}");
    assert(r.status=="201 Created"); auto j=response(r);
    return cJSON_GetObjectItem(j.get(),"instanceId")->valuestring;
}
int main() {
    // Large UDS responses must remain byte-for-byte compatible without putting
    // their hex payload into cJSON or allocating a complete printed response.
    for(size_t size:{size_t(0),size_t(1),size_t(255),size_t(256),size_t(257),size_t(4094)}) {
        std::vector<uint8_t> bytes(size);for(size_t i=0;i<size;++i)bytes[i]=i;
        auto metadata=object();cJSON_AddBoolToObject(metadata.get(),"ok",true);
        httpd_req_t req{"/test",HTTP_GET,0};
        assert(replyPayload(&req,metadata.get(),"200 OK",bytes)==ESP_OK);
        auto parsed=response(req);assert(parsed && cJSON_IsTrue(cJSON_GetObjectItem(parsed.get(),"ok")));
        assert(std::string(cJSON_GetObjectItem(parsed.get(),"payload")->valuestring)==hex(bytes.data(),bytes.size()));
        assert(!cJSON_HasObjectItem(metadata.get(),"payload"));
        assert(req.largestChunk<=512);
    }
    { auto metadata=object();httpd_req_t req{"/test",HTTP_GET,0};
      assert(replyPayload(&req,metadata.get(),"200 OK",{})==ESP_OK && req.output=="{\"payload\":\"\"}"); }

    {
        auto metadata=object();cJSON_AddBoolToObject(metadata.get(),"ok",true);
        std::vector<uint8_t> payload(4094,0xab);httpd_req_t req{"/test",HTTP_GET,0};
        cJSON_Hooks hooks{[](size_t size)->void *{return size>1024?nullptr:std::malloc(size);},std::free};
        cJSON_InitHooks(&hooks);
        auto result=replyPayload(&req,metadata.get(),"200 OK",payload);
        cJSON_InitHooks(nullptr);
        assert(result==ESP_OK && req.output.size()>8190);
        auto parsed=response(req);assert(parsed && strlen(cJSON_GetObjectItem(parsed.get(),"payload")->valuestring)==8188);
        httpd_req_t disconnected{"/test",HTTP_GET,0};disconnected.failChunkAt=3;
        assert(replyPayload(&disconnected,metadata.get(),"200 OK",payload)==ESP_FAIL && disconnected.chunkCalls==4);
    }
    for(size_t size:{size_t(0),size_t(1),size_t(256),size_t(4094)}) {
        std::vector<uint8_t> bytes(size);for(size_t i=0;i<size;++i)bytes[i]=i;
        httpd_req_t req{"/test",HTTP_GET,0};
        assert(replyBinary(&req,bytes)==ESP_OK && req.responseType=="application/octet-stream");
        assert(req.output.size()==size && (size==0 || !memcmp(req.output.data(),bytes.data(),size)));
    }
    // Secondary listener cannot enumerate, create or operate ECU instances.
    for(auto endpoint:{"/api/instances","/api/open","/api/instances/x/ecu/Connect"}) {
        for(auto method:{HTTP_GET,HTTP_POST}) {
            httpd_req_t req{endpoint,method,8,"not json"};
            req.user_ctx=const_cast<WebSite *>(&efigenieSite);
            handler(&req);
            assert(req.status=="404 Not Found" && req.offset==0);
        }
    }
    assert(instances.empty());
    assert(filePath("/index.html",efigenieSite)=="/mm/EFIGenie/index.html");
    auto first=opened(); auto second=opened(250000);
    assert(fake::rate==250000);
    {
        std::string uri="/api/instances/"+first+"/uds/TransferData";
        httpd_req_t req{uri.c_str(),HTTP_POST,26,"{\"blockSequenceCounter\":7}"};req.content_len=req.input.size();req.accept="application/octet-stream";
        handler(&req);assert(req.status=="200 OK" && req.responseType=="application/octet-stream" && req.output==std::string(1,char(7)));
        fake::negative=true;
        httpd_req_t rejected{uri.c_str(),HTTP_POST,req.input.size(),req.input};rejected.accept="application/octet-stream";
        handler(&rejected);assert(rejected.status=="422 Unprocessable Entity" && rejected.responseType=="application/json");
        assert(cJSON_GetObjectItem(response(rejected).get(),"negativeResponseCode")->valueint==0x22);
        fake::negative=false;
    }
    {
        fake::onTransmit=[](const twai_message_t &message) {if(message.data[1]==0x23)fake::enqueue({6,0x63,0,0,0,0,0x80});};
        std::string uri="/api/instances/"+first+"/ecu/ReadMemory";
        const std::string data="{\"address\":0,\"length\":1}";
        httpd_req_t req{uri.c_str(),HTTP_POST,data.size(),data};req.accept="application/octet-stream";
        handler(&req);assert(req.status=="200 OK" && req.responseType=="application/octet-stream" && req.output==std::string(1,char(0x80)));
        auto legacy=request(uri,data);assert(std::string(cJSON_GetObjectItem(response(legacy).get(),"data")->valuestring)=="80");
        fake::onTransmit={};
        uri="/api/instances/"+first+"/uds/UsesLZ4Compression";
        httpd_req_t structured{uri.c_str(),HTTP_POST,2,"{}"};structured.accept="application/octet-stream";
        handler(&structured);assert(structured.status=="200 OK" && structured.responseType=="application/json" && cJSON_HasObjectItem(response(structured).get(),"value"));
    }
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
    auto rejected=call(first,"ecu/EnableProgrammingMode");
    auto rejection=response(rejected);
    assert(rejected.status=="422 Unprocessable Entity");
    assert(cJSON_GetObjectItem(rejection.get(),"requestService")->valueint==0x10);
    assert(cJSON_GetObjectItem(rejection.get(),"negativeResponseCode")->valueint==0x22);
    assert(std::string(cJSON_GetObjectItem(rejection.get(),"function")->valuestring)=="EnableProgrammingMode");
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
    assert(filePath("/assets/app.js")=="/mm/Flasher/assets/app.js");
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
    auto binaryPrefix="/api/instances/"+transferId;
    auto raw=binaryRequestTest(binaryPrefix+"/ecu/WriteMemory?address=0x40014000", std::string(1,char(0xff)));
    assert(raw.status=="200 OK");
    assert(fake::tx.back().data[1]==0x36 && fake::tx.back().data[7]==0xff);
    raw=binaryRequestTest(binaryPrefix+"/uds/TransferData?blockSequenceCounter=7", std::string(1,char(0xa5)));
    assert(raw.status=="200 OK");
    assert(fake::tx.back().data[1]==0x36 && fake::tx.back().data[2]==7 && fake::tx.back().data[3]==0xa5);
    auto sent=fake::tx.size();
    assert(binaryRequestTest(binaryPrefix+"/ecu/WriteMemory?address=0&length=2", "x").status=="400 Bad Request");
    assert(binaryRequestTest(binaryPrefix+"/ecu/WriteMemory?address=0", std::string(4001,'x')).status=="413 Payload Too Large");
    assert(binaryRequestTest(binaryPrefix+"/uds/TransferData?blockSequenceCounter=256", "x").status=="400 Bad Request");
    assert(binaryRequestTest(binaryPrefix+"/flash/block?blockId=0&address=0&length=16", std::string(16,'x')).status=="409 Conflict");
    assert(binaryRequestTest(binaryPrefix+"/flash/block?blockId=0&address=0&length=16", "x").status=="400 Bad Request");
    assert(fake::tx.size()==sent); // Validation must precede any erase or transmission.
    auto streamingSession=std::find_if(instances.begin(),instances.end(),[&](const auto &s){return s->id==transferId;});
    UDSFlashBlock testBlock{}; testBlock.id=0; testBlock.address=0; testBlock.length=8;
    (*streamingSession)->flashBlocks.push_back(testBlock);
    std::vector<uint8_t> assembled;
    size_t expected=0;
    auto answer=[&](const std::vector<uint8_t>&p) {
        if(p[0]==0x31)fake::enqueue({6,0x71,1,0xff,1,0,0});
        else if(p[0]==0x34)fake::enqueue({4,0x74,0x20,0x0f,0xff});
        else if(p[0]==0x36) {
            uint8_t decoded[8]{};
            assert(p.size()>=4 && p[2]==0 && p[3]==8);
            assert(Kernel::DecodeLZ4Block(p.data()+4,p.size()-4,decoded,8)==Kernel::LZ4DecodeResult::Success);
            assert(std::all_of(decoded,decoded+8,[](uint8_t c){return c==0xa5;}));
            fake::enqueue({2,0x76,p[1]});
        } else if(p[0]==0x37)fake::enqueue({1,0x77});
        else assert(false);
    };
    fake::onTransmit=[&](const twai_message_t&m) {
        auto type=m.data[0]>>4;
        if(type==0)answer(std::vector<uint8_t>(m.data+1,m.data+1+(m.data[0]&15)));
        else if(type==1) {
            expected=((m.data[0]&15)<<8)|m.data[1];
            assembled.assign(m.data+2,m.data+8); fake::enqueue({0x30,0,0});
        } else if(type==2) {
            auto count=std::min(size_t(m.data_length_code-1),expected-assembled.size());
            assembled.insert(assembled.end(),m.data+1,m.data+1+count);
            if(assembled.size()==expected)answer(assembled);
        }
    };
    auto streamed=binaryRequestTest(binaryPrefix+"/flash/block?blockId=0&address=0&length=8",std::string(8,char(0xa5)));
    assert(streamed.status=="200 OK");
    auto streamedJson=response(streamed);
    assert(cJSON_GetObjectItem(streamedJson.get(),"bytes")->valueint==8);
    assert(cJSON_GetObjectItem(streamedJson.get(),"transfers")->valueint==1);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(streamedJson.get(),"compressed")));
    // E38 uses the same streaming protocol with a 2 MiB firmware limit.
    auto e38Opened=response(request("/api/open",R"({"type":"E38","baudRate":500000})"));
    std::string e38Id=cJSON_GetObjectItem(e38Opened.get(),"instanceId")->valuestring;
    auto e38Prefix="/api/instances/"+e38Id;
    auto e38Sent=fake::tx.size();
    assert(binaryRequestTest(e38Prefix+"/flash/block?blockId=0&address=0x200000&length=8",std::string(8,char(0xa5))).status=="400 Bad Request");
    assert(binaryRequestTest(e38Prefix+"/flash/block?blockId=0&address=0&length=8",std::string(8,char(0xa5))).status=="409 Conflict");
    assert(fake::tx.size()==e38Sent);
    instances.back()->flashBlocks.push_back(testBlock);
    auto e38Streamed=binaryRequestTest(e38Prefix+"/flash/block?blockId=0&address=0&length=8",std::string(8,char(0xa5)));
    assert(e38Streamed.status=="200 OK");
    assert(cJSON_GetObjectItem(response(e38Streamed).get(),"bytes")->valueint==8);
    assert(request("/api/close","{\"instanceId\":\""+e38Id+"\"}").status=="200 OK");
    auto gmOpened=response(request("/api/open",R"({"type":"GMCAN","baudRate":500000})"));
    std::string gmId=cJSON_GetObjectItem(gmOpened.get(),"instanceId")->valuestring;
    assert(binaryRequestTest("/api/instances/"+gmId+"/flash/block?blockId=0&address=0&length=8",std::string(8,char(0xa5))).status=="400 Bad Request");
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
    {
        // The real ISO-TP transport and SLCAN exchange frames through separate
        // manager endpoints, in both directions, alongside hardware traffic.
        class SocketBytes : public EmbeddedIOServices::ICommunicationService {
        public:
            std::string output;
            void Send(const void *p, size_t n) override { output.append(static_cast<const char *>(p), n); }
        } socket;
        CommunicationHandler_SLCAN slcan(socket, b.manager.CreateCANService(),
            [&](uint32_t baud, bool listen) { b.select(baud, listen); });
        socket.Receive("S6\rO\r", 5); socket.output.clear();
        const uint8_t request[] = {0x22,0x00};
        t.Send(request, sizeof(request)); slcan.poll();
        assert(socket.output == "t7E03022200\r");
        const std::string response = "t7E83026200\r";
        socket.Receive(response.data(), response.size());
        t.delay(1);
        assert(received == std::vector<uint8_t>({0x62,0x00}));
        received.clear();
        fake::enqueue({2,0x62,0x01}); t.delay(1);
        socket.output.clear(); slcan.poll();
        assert(socket.output == "t7E83026201\r");
        assert(received == std::vector<uint8_t>({0x62,0x01}));
        received.clear();
        // Later callers may freely overwrite the controller configuration.
        const std::string reconfigure = "C\rS5\rO\r";
        socket.Receive(reconfigure.data(), reconfigure.size()); assert(b.baud() == 250000);
        b.select(500000); assert(b.baud() == 500000);
    }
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
    // Stock ECU RAM loading has a conservative floor independent of an
    // advertised STmin=0. Kernel UDS streaming below retains the burst path.
    fake::tx.clear();fake::times.clear();fake::rx.clear();
    fake::onTransmit=[](const twai_message_t&m){if((m.data[0]>>4)==1)fake::enqueue({0x30,0,0});};
    t.minimumSeparationUs=1000;
    t.Send(data.data(),data.size());
    assert(t.failure.empty() && fake::tx.size()==21);
    for(size_t i=1;i<fake::times.size();++i)assert(fake::times[i]-fake::times[i-1]>=1000);
    t.minimumSeparationUs=0;
    // With zero STmin, consecutive frames are queued as a burst. Only the
    // first frame and the completed burst wait for hardware TX-idle.
    fake::queuedTx=true; fake::idleWaits=0; fake::tx.clear(); fake::rx.clear();
    fake::onTransmit=[](const twai_message_t&m){ if((m.data[0]>>4)==1)fake::enqueue({0x30,0,0}); };
    t.Send(data.data(),data.size());
    assert(t.failure.empty() && fake::tx.size()==21 && fake::idleWaits==2);
    fake::queuedTx=false;
    fake::onTransmit={}; fake::rx.clear();
    t.Send(data.data(),data.size()); assert(!t.failure.empty());
    b.stop(); std::cout<<"API lifecycle, baud switching, validation, and ISO-TP checks passed\n";
}
