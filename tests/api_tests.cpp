#include "../main/api.cpp"
#include <iostream>
#include "slcan_handler.h"
#include "LZ4.h"
#include "E92BookELoader.h"
#include <functional>

namespace fake {
int64_t now=0;
uint32_t rate=0, counter=0;
unsigned installs=0, pendingTx=0, idleWaits=0;
bool queuedTx=false, failTransmit=false, suppressTxCompletion=false;
uint32_t txAlerts=0, failedTx=0, busErrors=0;
std::function<bool(const twai_message_t&)> rejectFrame;
bool running=false, failInstall=false, respond=true, negative=false;
std::deque<twai_message_t> rx;
std::vector<twai_message_t> tx;
std::vector<int64_t> times;
std::function<void(const twai_message_t&)> onTransmit;
std::function<void()> onStart;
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
    if(fake::failInstall)return -1; fake::rate=t->quanta_resolution_hz ? t->quanta_resolution_hz / (1 + t->tseg_1 + t->tseg_2) : t->baud; ++fake::installs; return 0;
}
int twai_start() { fake::running=true; if(fake::onStart)fake::onStart(); return 0; }
int twai_get_status_info(twai_status_info_t*s) { s->state=fake::running?TWAI_STATE_RUNNING:0; s->msgs_to_tx=fake::pendingTx; s->tx_failed_count=fake::failedTx; s->bus_error_count=fake::busErrors; return 0; }
int twai_clear_receive_queue() { fake::rx.clear(); return 0; }
int twai_transmit(const twai_message_t*m,unsigned) {
    if(fake::failTransmit)return ESP_ERR_TIMEOUT;
    if(fake::queuedTx || fake::suppressTxCompletion)++fake::pendingTx;
    fake::tx.push_back(*m); fake::times.push_back(fake::now);
    if(fake::rejectFrame && fake::rejectFrame(*m)) {
        ++fake::failedTx;++fake::busErrors;fake::pendingTx=0;
        fake::txAlerts|=TWAI_ALERT_TX_FAILED|TWAI_ALERT_TX_IDLE;
        return 0;
    }
    if(!fake::queuedTx && !fake::suppressTxCompletion)fake::txAlerts|=TWAI_ALERT_TX_SUCCESS|TWAI_ALERT_TX_IDLE;
    if(fake::onTransmit)fake::onTransmit(*m);
    else if(fake::respond && (m->data[0]>>4)==0) {
        if(fake::negative)fake::enqueue({3,0x7f,m->data[1],0x22});
        else fake::enqueue({2,uint8_t(m->data[1]+0x40),m->data[2]});
    }
    return 0;
}
int twai_read_alerts(uint32_t *alerts,unsigned wait) {
    ++fake::idleWaits;
    if(!fake::suppressTxCompletion && fake::pendingTx) {
        fake::now+=fake::pendingTx*200;fake::pendingTx=0;
        fake::txAlerts|=TWAI_ALERT_TX_SUCCESS|TWAI_ALERT_TX_IDLE;
    }
    *alerts=fake::txAlerts;fake::txAlerts=0;
    if(!*alerts){vTaskDelay(wait);return ESP_ERR_TIMEOUT;}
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
    {
        auto metadata = object();
        auto *blocks = cJSON_AddArrayToObject(metadata.get(), "blocks");
        for (unsigned id = 0; id < 28; ++id) {
            auto block = object();
            cJSON_AddNumberToObject(block.get(), "id", id);
            cJSON_AddNumberToObject(block.get(), "address", id * 0x10000);
            cJSON_AddNumberToObject(block.get(), "length", 0x10000);
            cJSON_AddStringToObject(block.get(), "sha256", std::string(64, 'f').c_str());
            cJSON_AddItemToArray(blocks, block.release());
        }
        httpd_req_t req{"/test", HTTP_GET, 0};
        assert(replyPayload(&req, metadata.get(), "200 OK", {1, 0xff, 0}) == ESP_OK);
        assert(req.output.size() > 3000 && req.largestChunk <= 512);
        auto parsed = response(req);
        assert(cJSON_GetArraySize(cJSON_GetObjectItem(parsed.get(), "blocks")) == 28);
        assert(std::string(cJSON_GetObjectItem(parsed.get(), "payload")->valuestring) == "01ff00");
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
    {
        fake::onTransmit = [](const twai_message_t &) { assert(false && "flash layout must not send CAN"); };
        const auto result = call(first, "uds/GetFlashLayout");
        assert(result.status == "200 OK");
        auto parsed = response(result);
        auto *blocks = cJSON_GetObjectItem(parsed.get(), "blocks");
        assert(cJSON_GetArraySize(blocks) == 28);
        const auto *block = cJSON_GetArrayItem(blocks, 1);
        assert(cJSON_GetObjectItem(block, "id")->valueint == 1);
        assert(cJSON_GetObjectItem(block, "address")->valueint == 0x4000);
        assert(cJSON_GetObjectItem(block, "length")->valueint == 0xC000);
        assert(!cJSON_HasObjectItem(block, "sha256"));
        fake::onTransmit = {};
    }
    auto r=call(first,"uds/TesterPresent");
    assert(r.status=="200 OK" && fake::rate==500000);
    auto installs=fake::installs;
    call(first,"uds/TesterPresent"); assert(fake::installs==installs);
    call(second,"uds/TesterPresent"); assert(fake::rate==250000);
    {
        auto probe = [&](bool kernelSignature) {
            fake::onTransmit = [kernelSignature](const twai_message_t &message) {
                assert(fake::rate == 500000 && !message.ss && message.identifier == 0x7e0);
                assert(message.data_length_code == 4 && message.data[1] == 0x22 &&
                       message.data[2] == 0xf1 && message.data[3] == 0xa0);
                fake::enqueue({7, 0x62, 0xf1, 0xa0, 'M', 'P', 'K', uint8_t(kernelSignature ? 1 : 2)});
            };
            const auto result = call(second, "ecu/ProbeKernel");
            assert(result.status == "200 OK");
            assert(cJSON_IsTrue(cJSON_GetObjectItem(response(result).get(), "running")) == kernelSignature);
            assert(fake::rate == (kernelSignature ? 500000 : 250000));
        };
        probe(false);
        probe(true);
        const auto installsBeforeTimeout = fake::installs;
        fake::suppressTxCompletion = true;
        fake::onTransmit = [](const twai_message_t &) {};
        const auto missed = call(second, "ecu/ProbeKernel");
        assert(missed.status == "200 OK");
        assert(cJSON_IsFalse(cJSON_GetObjectItem(response(missed).get(), "running")));
        assert(fake::installs == installsBeforeTimeout + 1 && fake::rate == 500000);
        fake::suppressTxCompletion = false;
        fake::pendingTx = 0;
        fake::onTransmit = [](const twai_message_t &message) {
            assert(fake::rate == 500000 && !message.ss);
            fake::enqueue({2, 0x7e, 0});
        };
        assert(call(second, "uds/TesterPresent").status == "200 OK");
        fake::onTransmit = {};
    }
    {
        fake::onTransmit = [](const twai_message_t &message) {
            assert(message.data[0] == 2 && message.data[1] == 0x10 && message.data[2] == 2);
            fake::enqueue({1, 0x99});
        };
        const auto result = call(first, "ecu/EnableProgrammingMode");
        assert(result.status == "200 OK");
        assert(cJSON_IsTrue(cJSON_GetObjectItem(response(result).get(), "kernelReady")));
        fake::onTransmit = {};
    }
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
    // Stream three stock-loader chunks in one HTTP request. The request body
    // is ordered tail first, and each CAN write must be acknowledged before
    // starting the next. STmin=0 permits a queued consecutive-frame burst.
    {
        constexpr size_t chunkSize = 2042;
        constexpr uint32_t address = 0x40014000;
        const std::string body = std::string(17, 'T') + std::string(chunkSize, 'B') + std::string(chunkSize, 'A');
        const auto path = binaryPrefix + "/kernel/Load?address=0x40014000&length=" + std::to_string(body.size());
        std::vector<std::vector<uint8_t>> writes;
        std::vector<uint8_t> message;
        std::vector<size_t> downloads;
        size_t expected = 0;
        bool executed = false;
        bool rejectWrite = false;
        fake::onTransmit = [&](const twai_message_t &m) {
            const auto kind = m.data[0] >> 4;
            if (kind == 0 && m.data[1] == 0x34) {
                downloads.push_back((size_t(m.data[3]) << 16) | (size_t(m.data[4]) << 8) | m.data[5]);
                fake::enqueue({1, 0x74});
            } else if (kind == 1) {
                expected = ((m.data[0] & 15) << 8) | m.data[1];
                message.assign(m.data + 2, m.data + 8);
                fake::enqueue({0x30, 0, 0});
            } else if (kind == 2) {
                message.insert(message.end(), m.data + 1, m.data + m.data_length_code);
                if (message.size() == expected) {
                    writes.push_back(message);
                    if (rejectWrite) fake::enqueue({3, 0x7f, 0x36, 0x22});
                    else fake::enqueue({1, 0x76});
                }
            } else {
                assert(kind == 0 && m.data[1] == 0x36 && m.data[2] == 0x80);
                executed = true;
                fake::enqueue({1, 0x99});
            }
        };
        fake::queuedTx = true;
        fake::idleWaits = 0;
        const auto loaded = binaryRequestTest(path, body);
        assert(loaded.status == "200 OK" && executed);
        assert(cJSON_GetObjectItem(response(loaded).get(), "bytes")->valueint == int(body.size()));
        assert(downloads == std::vector<size_t>({23, 2048, 2048}));
        assert(writes.size() == 3 && fake::idleWaits == 10);
        for (size_t i = 0; i < writes.size(); ++i) {
            const auto &write = writes[i];
            const uint32_t writtenAddress = (uint32_t(write[2]) << 24) | (uint32_t(write[3]) << 16) |
                (uint32_t(write[4]) << 8) | write[5];
            assert(write[0] == 0x36 && write[1] == 0);
            assert(writtenAddress == address + (2 - i) * chunkSize);
            assert(write.size() == (i == 0 ? 23 : 2048));
            assert(std::all_of(write.begin() + 6, write.end(), [&](uint8_t b) {
                return b == (i == 0 ? 'T' : i == 1 ? 'B' : 'A');
            }));
        }
        fake::queuedTx = false;
        rejectWrite = true;
        writes.clear(); downloads.clear(); executed = false;
        const auto rejected = binaryRequestTest(path, body);
        assert(rejected.status == "422 Unprocessable Entity" && writes.size() == 1 && !executed);
        fake::onTransmit = {};
        const auto beforeInvalid = fake::tx.size();
        assert(binaryRequestTest(binaryPrefix + "/kernel/Load?address=0&length=1", "x").status == "400 Bad Request");
        assert(fake::tx.size() == beforeInvalid);
    }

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
    auto receiveCallback = t.RegisterReceiveCallBack([&](auto*,const void*p,size_t n){received.assign((const uint8_t*)p,(const uint8_t*)p+n);return n;});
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
    assert(t.recoverInitialFlowControlTimeout() && t.failure.empty());
    assert(!t.recoverInitialFlowControlTimeout());
    fake::onTransmit=[](const twai_message_t &m) {
        if ((m.data[0] >> 4) == 1) fake::enqueue({0x30, 1, 0});
    };
    t.Send(data.data(),data.size());
    assert(t.failure == "ISO-TP flow control timeout");
    assert(!t.recoverInitialFlowControlTimeout()); // One consecutive frame was sent.
    fake::onTransmit={};
    // BAM session options are validated without exposing the password in metadata.
    assert(request("/api/open", R"({"type":"E38","mode":"bam","baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF","kernelSize":131072})").status == "400 Bad Request");
    assert(request("/api/open", R"({"type":"E78","mode":"bam","baudRate":200000,"shadowPassword":"0000FACECAFEBEEF","kernelSize":131072})").status == "400 Bad Request");
    assert(request("/api/open", R"({"type":"E92","mode":"bam","baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF","kernelSize":262144})").status == "400 Bad Request");
    auto bamOpen = request("/api/open", R"({"type":"E92","mode":"bam","baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF","kernelSize":262128})");
    assert(bamOpen.status == "201 Created");
    assert(bamOpen.output.find("FEEDFACECAFEBEEF") == std::string::npos);
    auto bamJSON = response(bamOpen);
    const std::string bamID = cJSON_GetObjectItem(bamJSON.get(), "instanceId")->valuestring;
    std::vector<int64_t> bamTransmitTimes;
    fake::onTransmit = [&](const twai_message_t &frame) {
        assert(frame.identifier == 0x11 || frame.identifier == 0x12);
        bamTransmitTimes.push_back(fake::now);
        auto echo = frame; echo.identifier -= 0x10; fake::rx.push_back(echo);
    };
    auto bamUnlock = request("/api/instances/" + bamID + "/ecu/UnlockECU", "{}");
    assert(bamUnlock.status == "200 OK");
    assert(bamTransmitTimes.size() == 2 && bamTransmitTimes[1] - bamTransmitTimes[0] == 0);
    auto bamEnable = request("/api/instances/" + bamID + "/ecu/EnableProgrammingMode", "{}");
    assert(bamEnable.status == "200 OK" && bamTransmitTimes.size() == 2);
    fake::onTransmit = {};
    request("/api/close", "{\"instanceId\":\"" + bamID + "\"}");
    // Echo failures stop immediately, including an unanswered initial password.
    for (const std::string scenario : {"fallback", "silent", "bad password echo", "header timeout", "data timeout", "explicit rate", "transport error"}) {
        const uint32_t initialRate = scenario == "explicit rate" ? 400000 : 200000;
        auto openedBam = request("/api/open", "{\"type\":\"E92\",\"mode\":\"bam\",\"baudRate\":" + std::to_string(initialRate) +
            ",\"shadowPassword\":\"FEEDFACECAFEBEEF\",\"kernelAddress\":1073807360,\"kernelSize\":16}");
        assert(openedBam.status == "201 Created");
        auto openedJSON = response(openedBam);
        const std::string id = cJSON_GetObjectItem(openedJSON.get(), "instanceId")->valuestring;
        const std::string path = "/api/instances/" + id + "/ecu/";
        std::vector<std::pair<uint32_t,uint32_t>> attempts;
        fake::onTransmit = [&](const twai_message_t &frame) {
            attempts.emplace_back(fake::rate,frame.identifier);
            if (scenario == "silent" || scenario == "explicit rate" ||
                (scenario == "fallback" && fake::rate == 200000) ||
                (scenario == "header timeout" && frame.identifier == 0x12) ||
                (scenario == "data timeout" && frame.identifier == 0x13)) return;
            auto echo = frame; echo.identifier -= 0x10;
            if (scenario == "bad password echo") echo.data[0] ^= 1;
            fake::rx.push_back(echo);
        };
        fake::failTransmit = scenario == "transport error";
        auto unlock = scenario == "fallback"
            ? request(path + "WriteMemory", R"({"address":1073807360,"data":"0001020304050607"})")
            : request(path + "UnlockECU", "{}");
        fake::failTransmit = false;
        if (scenario == "data timeout") {
            assert(unlock.status == "200 OK");
            assert(request(path + "WriteMemory", R"({"address":1073807360,"data":"0001020304050607"})").status == "502 Bad Gateway");
            assert(attempts.size() == 3 && fake::rate == 200000);
        } else {
            assert(unlock.status == "502 Bad Gateway");
            assert(fake::rate == initialRate);
            assert(attempts.size() == (scenario == "header timeout" ? 2U : scenario == "transport error" ? 0U : 1U));
            const auto count = attempts.size();
            assert(request(path + "UnlockECU", "{}").status != "200 OK");
            assert(attempts.size() == count);
        }
        fake::onTransmit = {};
        request("/api/close", "{\"instanceId\":\"" + id + "\"}");
    }
    auto directBam = request("/api/open", R"({"type":"E78","mode":"bam","baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF","kernelAddress":"0x40014000","kernelSize":32704})");
    assert(directBam.status == "201 Created");
    auto directJSON = response(directBam);
    const std::string directID = cJSON_GetObjectItem(directJSON.get(), "instanceId")->valuestring;
    fake::onTransmit = [&](const twai_message_t &frame) {
        if (frame.identifier == 0x12) {
            const uint8_t expected[] = {0x40,0x01,0x40,0x00,0x00,0x00,0x7F,0xC0};
            assert(std::equal(std::begin(expected),std::end(expected),frame.data));
        }
        auto echo=frame; echo.identifier-=0x10; fake::rx.push_back(echo);
    };
    assert(request("/api/instances/"+directID+"/ecu/UnlockECU","{}").status == "200 OK");
    fake::onTransmit = {};
    request("/api/close", "{\"instanceId\":\""+directID+"\"}");
    assert(request("/api/open", R"({"type":"E78","mode":"bam","baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF","kernelAddress":"0x40013FF8","kernelSize":32704})").status == "400 Bad Request");
    // The final echo completes the BAM upload, but WiCAN still requires the
    // direct E78 kernel to announce ready at 500 kbit/s.
    for (bool sendsReady : {false, true}) {
        auto opened = request("/api/open", R"({"type":"E78","mode":"bam","baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF","kernelAddress":"0x40014000","kernelSize":16})");
        assert(opened.status == "201 Created");
        auto json = response(opened);
        const std::string id = cJSON_GetObjectItem(json.get(), "instanceId")->valuestring;
        fake::onStart = [&] { if (sendsReady && fake::rate == 500000) fake::enqueue({1,0x99}); };
        fake::onTransmit = [](const twai_message_t &frame) {
            assert(fake::rate == 200000);
            auto echo = frame; echo.identifier -= 0x10; fake::rx.push_back(echo);
        };
        const auto path = "/api/instances/" + id + "/ecu/";
        auto loaded = binaryRequestTest(path + "WriteMemory?address=0x40014000", std::string(16, 'K'));
        assert(loaded.status == (sendsReady ? "200 OK" : "502 Bad Gateway"));
        auto executed = request(path + "ExecuteMemory", R"({"address":"0x40014000"})");
        assert((executed.status == "200 OK") == sendsReady);
        assert(fake::rate == 500000);
        fake::onStart = {}; fake::onTransmit = {};
        request("/api/close", "{\"instanceId\":\"" + id + "\"}");
    }
    assert(request("/api/open", R"({"type":"GPEC2A"})").status == "400 Bad Request");
    assert(request("/api/open", R"({"type":"GPEC2A","mode":"bam","baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF"})").status == "400 Bad Request");
    constexpr unsigned sblFrames = sizeof(E92TinySbl) / 8;
    constexpr unsigned bridgeFrames = sizeof(E92BookEBridge) / 8;
    constexpr unsigned streamFrames = 8192 + bridgeFrames;
    const std::string bookEOptions = R"({"type":"E92","mode":"bam","bamBookE":true,"baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF"})";
    // The caller selects the BAM rate. WiCAN streams without added pacing
    // and switches locally to receive kernel ready at 500k.
    for (unsigned rate : {200000U, 100000U, 250000U, 400000U}) {
        auto options = bookEOptions;
        options.replace(options.find("200000"), 6, std::to_string(rate));
        if (rate != 200000) options.replace(options.find("E92"), 3, "GPEC2A");
        auto opened = request("/api/open", options);
        assert(opened.status == "201 Created");
        auto json = response(opened);
        const std::string id = cJSON_GetObjectItem(json.get(), "instanceId")->valuestring;
        const std::string kernel(4099, 'K');
        unsigned stage1 = 0, raw = 0;
        int64_t last = 0;
        fake::onStart = [] { if (fake::rate == 500000) fake::enqueue({1,0x99}); };
        fake::onTransmit = [&](const twai_message_t &frame) {
            if (stage1 == sblFrames) {
                assert(frame.identifier == 0x11 && frame.data_length_code == 8 && frame.ss);
                if (raw) assert(fake::now == last);
                last = fake::now;
                for (unsigned i = 0; i < 8; ++i) {
                    const size_t offset = raw * 8 + i;
                    const uint8_t expected = offset < sizeof(E92BookEBridge) ? E92BookEBridge[offset]
                        : offset < sizeof(E92BookEBridge) + kernel.size() ? 'K' : 0;
                    assert(frame.data[i] == expected);
                }
                ++raw;
                auto echo = frame; echo.identifier = 0x31; fake::rx.push_back(echo);
                return;
            }
            assert(fake::rate == rate);
            if (frame.identifier == 0x13) {
                assert(std::equal(frame.data, frame.data + 8, E92TinySbl + stage1 * 8));
                ++stage1;
            }
            auto echo = frame; echo.identifier -= 0x10; fake::rx.push_back(echo);
        };
        auto loaded = binaryRequestTest("/api/instances/" + id + "/sbl/LoadKernel", kernel);
        assert(loaded.status == "200 OK" && raw == streamFrames && stage1 == sblFrames);
        auto report = response(loaded);
        assert(cJSON_GetObjectItem(report.get(), "sblEchoedFrames")->valueint == int(streamFrames));
        assert(cJSON_GetObjectItem(report.get(), "canAckedFrames")->valueint == int(streamFrames));
        assert(fake::rate == 500000);
        fake::onStart = {}; fake::onTransmit = {};
        request("/api/close", "{\"instanceId\":\"" + id + "\"}");
    }
    {
        auto opened = request("/api/open", R"({"type":"GPEC2A","mode":"bam","bamBookE":true,"bamAutobaud":true,"baudRate":200000,"shadowPassword":"FEEDFACECAFEBEEF"})");
        assert(opened.status == "201 Created");
        auto json = response(opened);
        const std::string id = cJSON_GetObjectItem(json.get(), "instanceId")->valuestring;
        unsigned frames = 0;
        int64_t syncTime = 0;
        fake::onTransmit = [&](const twai_message_t &frame) {
            assert(fake::rate == 200000 && frame.ss);
            if (frames++ == 0) {
                assert(frame.identifier == 0x000 && frame.data_length_code == 0);
                syncTime = fake::now;
            } else {
                assert(frame.identifier == 0x011 && frame.data_length_code == 8);
                assert(fake::now - syncTime >= 20000);
            }
        };
        auto loaded = binaryRequestTest("/api/instances/" + id + "/sbl/LoadKernel", "kernel");
        assert(loaded.status == "502 Bad Gateway" && frames == 2);
        fake::onTransmit = {};
        request("/api/close", "{\"instanceId\":\"" + id + "\"}");
    }
    // A BAM password echo stops the stream and tells the caller to reconnect.
    for (unsigned echoPosition : {1U,streamFrames}) {
        auto opened=request("/api/open",bookEOptions);
        auto json=response(opened);
        const std::string id=cJSON_GetObjectItem(json.get(),"instanceId")->valuestring;
        bool streaming=false;
        fake::onStart = [] { if (fake::rate == 500000) fake::enqueue({1,0x99}); };
        unsigned passwords=0,headers=0,dataFrames=0,raw=0,total=0;
        fake::onTransmit=[&](const twai_message_t &out) {
            if(streaming) {
                assert(out.identifier==0x11 && out.data_length_code==8 && out.ss);
                ++raw;++total;
                if(passwords==1 && raw==echoPosition) {
                    auto echo=out;echo.identifier=1;fake::rx.push_back(echo);
                    streaming=false; // ECU returned to password phase.
                } else {
                    auto ack=out;ack.identifier=0x31;fake::rx.push_back(ack);
                }
                return;
            }
            if(out.identifier==0x11) {++passwords;raw=dataFrames=0;}
            if(out.identifier==0x12)++headers;
            if(out.identifier==0x13 && ++dataFrames==sblFrames)streaming=true;
            auto echo=out;echo.identifier-=0x10;fake::rx.push_back(echo);
        };
        auto loaded=binaryRequestTest("/api/instances/"+id+"/sbl/LoadKernel","kernel");
        assert(loaded.status=="502 Bad Gateway" && passwords==1 && headers==1 && total==echoPosition);
        auto report=response(loaded);
        assert(cJSON_IsTrue(cJSON_GetObjectItem(report.get(),"restartUpload")));
        assert(cJSON_GetObjectItem(report.get(),"streamCanId")->valueint==0x11);
        assert(cJSON_GetObjectItem(report.get(),"frames")->valueint==int(echoPosition));
        fake::onStart={};fake::onTransmit={};request("/api/close","{\"instanceId\":\""+id+"\"}");
    }
    // A missing or corrupt SBL echo stops at the first unverified frame, without replay.
    for(bool corrupt : {false,true}) {
        auto opened=request("/api/open",bookEOptions);
        auto json=response(opened);const std::string id=cJSON_GetObjectItem(json.get(),"instanceId")->valuestring;
        bool streaming=false;unsigned passwords=0,dataFrames=0,raw=0;
        fake::onTransmit=[&](const twai_message_t &out) {
            if(streaming) {
                assert(out.identifier==0x11);++raw;
                if(raw==3 && !corrupt)return;
                auto ack=out;ack.identifier=0x31;if(raw==3)ack.data[0]^=1;
                fake::rx.push_back(ack);return;
            }
            if(out.identifier==0x11)++passwords;
            if(out.identifier==0x13 && ++dataFrames==sblFrames)streaming=true;
            auto ack=out;ack.identifier-=0x10;fake::rx.push_back(ack);
        };
        auto loaded=binaryRequestTest("/api/instances/"+id+"/sbl/LoadKernel","kernel");
        assert(loaded.status=="502 Bad Gateway" && raw==3 && passwords==1);
        assert(loaded.output.find(corrupt?"SBL echo mismatch at frame 3":"SBL echo timeout at frame 3")!=std::string::npos);
        auto report=response(loaded);
        assert(cJSON_GetObjectItem(report.get(),"sblEchoedFrames")->valueint==2);
        assert(cJSON_GetObjectItem(report.get(),"canAckedFrames")->valueint==3);
        assert(cJSON_GetObjectItem(report.get(),"sblEchoedBytes")->valueint==16);
        fake::onTransmit={};request("/api/close","{\"instanceId\":\""+id+"\"}");
    }
    // A failed hardware TX is distinct from an acknowledged frame lacking an SBL echo.
    {
        auto opened=request("/api/open",bookEOptions);
        auto json=response(opened);const std::string id=cJSON_GetObjectItem(json.get(),"instanceId")->valuestring;
        bool streaming=false;unsigned dataFrames=0,raw=0;
        fake::rejectFrame=[&](const twai_message_t &out){return streaming && out.identifier==0x11 && ++raw==2;};
        fake::onTransmit=[&](const twai_message_t &out){
            auto ack=out;
            if(streaming)ack.identifier=0x31;
            else {ack.identifier-=0x10;if(out.identifier==0x13 && ++dataFrames==sblFrames)streaming=true;}
            fake::rx.push_back(ack);
        };
        auto loaded=binaryRequestTest("/api/instances/"+id+"/sbl/LoadKernel","kernel");
        assert(loaded.status=="502 Bad Gateway" && raw==2);
        auto report=response(loaded);
        assert(cJSON_GetObjectItem(report.get(),"canAckedFrames")->valueint==1);
        assert(cJSON_GetObjectItem(report.get(),"canTxFailedFrames")->valueint==1);
        assert(cJSON_GetObjectItem(report.get(),"sblEchoedFrames")->valueint==1);
        assert(std::string(cJSON_GetObjectItem(report.get(),"lastCanTxStatus")->valuestring)=="failed");
        fake::onTransmit={};fake::rejectFrame={};request("/api/close","{\"instanceId\":\""+id+"\"}");
    }
    // A silent BAM stops after one password exchange at the selected rate.
    {
        auto opened=request("/api/open",bookEOptions);
        auto json=response(opened);
        const std::string id=cJSON_GetObjectItem(json.get(),"instanceId")->valuestring;
        unsigned passwords=0;
        fake::onTransmit=[&](const twai_message_t &frame) {assert(frame.identifier==0x11);++passwords;};
        auto loaded=binaryRequestTest("/api/instances/"+id+"/sbl/LoadKernel","kernel");
        assert(loaded.status=="502 Bad Gateway" && passwords==1 && fake::rate==200000);
        auto report=response(loaded);
        assert(cJSON_GetObjectItem(report.get(),"frames")->valueint==0);
        fake::onTransmit={};request("/api/close","{\"instanceId\":\""+id+"\"}");
    }
    // Stale success must not turn a missing completion into ACK success.
    {
        b.select(100000);
        fake::onTransmit=[](const twai_message_t &){};
        fake::txAlerts=TWAI_ALERT_TX_SUCCESS;
        fake::suppressTxCompletion=true;
        twai_message_t out{};out.identifier=0x11;out.data_length_code=8;out.ss=true;
        auto result=b.sendFrameConfirmed(out,2000);
        assert(result.status==CANBus::TxStatus::Timeout);
        fake::suppressTxCompletion=false;fake::pendingTx=0;fake::txAlerts=0;fake::onTransmit={};
    }
    t.UnRegisterReceiveCallBack(receiveCallback);
    fake::onTransmit = {};
    fake::failTransmit = true;
    bool queueFailure = false;
    try { twai_message_t m{}; m.identifier=0x7E0; m.data_length_code=8; b.sendFrame(m); }
    catch(const std::runtime_error &error) {
        const std::string message=error.what();
        queueFailure = message.find("CAN TX queue timed out after 250 ms") != std::string::npos &&
            message.find("ID=0x7E0") != std::string::npos && message.find("TEC=") != std::string::npos;
    }
    assert(queueFailure); fake::failTransmit = false;
    b.stop(); std::cout<<"API lifecycle, baud switching, validation, and ISO-TP checks passed\n";
}
