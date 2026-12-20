#include "api.h"
#include "bound_http_server.h"
#include "http_dispatch.h"
#include "storage_path.h"
#include "can_transport.h"
#include "flash_stream.h"
#include "esp_timer.h"
#include "ECUService_E38.h"
#include "ECUService_E39.h"
#include "ECUService_E67.h"
#include "ECUService_E78.h"
#include "ECUService_E92.h"
#include "bam_can_adapter.h"
#include "ECUService_BAM.h"
#include "E92BookELoader.h"
#include "E39BookELoader.h"
#include "E78BookELoader.h"
#include "UDS.h"
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_random.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <deque>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr size_t maxBody = 12288;
constexpr size_t maxBytes = 4000;
constexpr uint32_t e92SblAddress = 0x4000F000;
static_assert(sizeof(E92TinySbl) < 240 && sizeof(E92TinySbl) % 8 == 0);
static_assert(sizeof(E92BookEBridge) % 8 == 0 && sizeof(E92BookEBridge) + sizeof(E92TinySbl) <= 0x1000);
struct APIError : std::runtime_error {
    const char *status;
    APIError(const char *status, const std::string &text) : std::runtime_error(text), status(status) {}
};
[[noreturn]] void bad(const std::string &text) { throw APIError("400 Bad Request", text); }
using JSON = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
JSON object() { return JSON(cJSON_CreateObject(), cJSON_Delete); }
JSON body(httpd_req_t *req) {
    if (req->content_len > maxBody) throw APIError("413 Payload Too Large", "JSON body exceeds 12288 bytes");
    if (!req->content_len) return object();
    std::string text(req->content_len, '\0');
    size_t done = 0;
    while (done < text.size()) {
        int n = httpd_req_recv(req, text.data() + done, text.size() - done);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) throw APIError("408 Request Timeout", "request body timed out");
        if (n <= 0) bad("incomplete request body");
        done += n;
    }
    const char *end = nullptr;
    JSON json(cJSON_ParseWithLengthOpts(text.c_str(), text.size() + 1, &end, true), cJSON_Delete);
    if (!json || !cJSON_IsObject(json.get())) bad("expected a JSON object");
    return json;
}
bool binaryRequest(httpd_req_t *req) {
    char contentType[80]{};
    if (httpd_req_get_hdr_value_str(req, "Content-Type", contentType, sizeof(contentType)) != ESP_OK) return false;
    constexpr size_t n = sizeof("application/octet-stream") - 1;
    return strncasecmp(contentType, "application/octet-stream", n) == 0 &&
        (contentType[n] == 0 || contentType[n] == ';');
}
JSON queryParameters(httpd_req_t *req) {
    auto json = object();
    std::string uri(req->uri);
    auto question = uri.find('?');
    if (question == std::string::npos) return json;
    size_t start = question + 1;
    while (start < uri.size()) {
        auto end = uri.find('&', start);
        auto token = uri.substr(start, end == std::string::npos ? end : end - start);
        auto equals = token.find('=');
        if (equals == std::string::npos || equals == 0) bad("invalid binary request metadata");
        auto key = token.substr(0, equals), value = token.substr(equals + 1);
        // Only numeric fields are accepted here; decimal and literal 0x values
        // need no URL decoding. Reject duplicate keys rather than guessing.
        if (key != "address" && key != "length" && key != "blockId" && key != "blockSequenceCounter")
            bad("unknown binary request parameter");
        if (cJSON_HasObjectItem(json.get(), key.c_str())) bad("duplicate binary request parameter");
        cJSON_AddStringToObject(json.get(), key.c_str(), value.c_str());
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return json;
}
void readBinary(httpd_req_t *req, uint8_t *data, size_t count) {
    size_t done = 0;
    while (done < count) {
        int n = httpd_req_recv(req, reinterpret_cast<char *>(data + done), count - done);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) throw APIError("408 Request Timeout", "binary upload timed out");
        if (n <= 0) bad("incomplete binary upload");
        done += n;
    }
}
std::vector<uint8_t> binaryChunk(httpd_req_t *req) {
    if (req->content_len > maxBytes) throw APIError("413 Payload Too Large", "binary chunk exceeds 4000 bytes");
    std::vector<uint8_t> data(req->content_len);
    readBinary(req, data.data(), data.size());
    return data;
}
std::string hex(const uint8_t *data, size_t size) {
    static const char digits[] = "0123456789abcdef";
    std::string result; result.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) { result += digits[data[i] >> 4]; result += digits[data[i] & 15]; }
    return result;
}
struct Args {
    cJSON *json;
    cJSON *get(const char *key) const { return cJSON_GetObjectItemCaseSensitive(json, key); }
    uint64_t number(const char *key, uint64_t maximum, uint64_t fallback = 0, bool required = true) const {
        auto *v = get(key);
        if (!v) { if (required) bad(std::string("missing ") + key); return fallback; }
        if (cJSON_IsNumber(v)) {
            double x = v->valuedouble;
            if (!std::isfinite(x) || x < 0 || x > 9007199254740991.0 || std::floor(x) != x)
                bad(std::string(key) + ": expected an exact unsigned integer; use a string for uint64 values");
            auto n = uint64_t(x);
            if (n > maximum) bad(std::string(key) + ": out of range");
            return n;
        }
        if (!cJSON_IsString(v)) bad(std::string(key) + ": expected unsigned integer or decimal/0x string");
        const char *s = v->valuestring;
        int base = 10;
        if (s[0] == '0' && s[1] == 'x') { s += 2; base = 16; }
        if (!*s) bad(std::string(key) + ": empty number");
        for (const char *p = s; *p; ++p)
            if (!( (*p >= '0' && *p <= '9') || (base == 16 && ((*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))) ))
                bad(std::string(key) + ": invalid unsigned integer");
        errno = 0; char *end = nullptr;
        auto n = strtoull(s, &end, base);
        if (errno || !end || *end || n > maximum) bad(std::string(key) + ": out of range");
        return n;
    }
    uint8_t u8(const char *key, uint8_t fallback = 0, bool required = true) const { return number(key, UINT8_MAX, fallback, required); }
    uint16_t u16(const char *key) const { return number(key, UINT16_MAX); }
    uint32_t u32(const char *key, uint32_t fallback = 0, bool required = true) const { return number(key, UINT32_MAX, fallback, required); }
    uint64_t u64(const char *key) const { return number(key, UINT64_MAX); }
    bool boolean(const char *key, bool fallback = false, bool required = false) const {
        auto *v = get(key);
        if (!v) { if (required) bad(std::string("missing ") + key); return fallback; }
        if (!cJSON_IsBool(v)) bad(std::string(key) + ": expected boolean");
        return cJSON_IsTrue(v);
    }
    std::string string(const char *key) const {
        auto *v = get(key);
        if (!cJSON_IsString(v)) bad(std::string(key) + ": expected string");
        return v->valuestring;
    }
    std::vector<uint8_t> bytes(const char *key, bool required = true) const {
        if (!get(key) && !required) return {};
        auto s = string(key);
        if (s.size() % 2 || s.size() / 2 > maxBytes) bad(std::string(key) + ": expected even-length hex string, at most 4000 bytes");
        auto nibble = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            bad("invalid hex byte string");
        };
        std::vector<uint8_t> result; result.reserve(s.size() / 2);
        for (size_t i = 0; i < s.size(); i += 2) result.push_back((nibble(s[i]) << 4) | nibble(s[i+1]));
        return result;
    }
    std::vector<uint16_t> identifiers() const {
        auto *v = get("identifiers");
        if (!cJSON_IsArray(v) || !cJSON_GetArraySize(v) || cJSON_GetArraySize(v) > 2047)
            bad("identifiers: expected 1..2047 uint16 identifiers");
        std::vector<uint16_t> out;
        cJSON *item;
        cJSON_ArrayForEach(item, v) {
            auto wrapper = object();
            cJSON_AddItemToObject(wrapper.get(), "value", cJSON_Duplicate(item, true));
            out.push_back(Args{wrapper.get()}.u16("value"));
        }
        return out;
    }
};
CANBus &bus = can_bus();
struct Instance {
    std::string id, type;
    uint32_t baud, rx, tx;
    bool extended;
    CANTransport transport;
    std::unique_ptr<BamCANAdapter> bamCan;
    std::unique_ptr<IECUService> ecu;
    ECUService_BAM *bam = nullptr;
    UDS uds;
    std::vector<UDSFlashBlock> flashBlocks;
    bool bamBookE = false, bamAutobaud = false, bamKernelReady = false;
    Instance(std::string id, std::string type, uint32_t baud, uint32_t rx, uint32_t tx,
             bool extended, uint32_t timeout, uint32_t pending, const Args &options)
        : id(id), type(type), baud(baud), rx(rx), tx(tx), extended(extended),
          transport(bus, rx, tx, extended),
          uds(&transport, [this](uint32_t ms) { transport.delay(ms); }, timeout, pending) {
        auto delay = [this](uint32_t ms) { transport.delay(ms); };
        if (options.get("mode") && options.string("mode") != "stock" && options.string("mode") != "bam")
            bad("mode must be stock or bam");
        bamAutobaud = options.boolean("bamAutobaud");
        if (bamAutobaud && (type != "GPEC2A" || baud != 200000 ||
                           !options.get("mode") || options.string("mode") != "bam" || !options.boolean("bamBookE")))
            bad("BAM autobaud requires GPEC2A Book E recovery at 200 kbit/s");
        if (options.get("mode") && options.string("mode") == "bam") {
            const bool mpc5566 = type == "E39" || type == "E78";
            if (!mpc5566 && type != "E92" && type != "GPEC2A") bad("BAM recovery requires E39, E78, E92, or GPEC2A");
            if (extended) bad("BAM requires standard CAN identifiers");
            auto password = options.bytes("shadowPassword");
            if (password.size() != 8) bad("shadowPassword must contain exactly 8 bytes");
            for (size_t i = 0; i < 8; i += 2)
                if ((password[i] == 0 && password[i+1] == 0) || (password[i] == 255 && password[i+1] == 255))
                    bad("BAM password halfwords must not be 0000 or FFFF");
            bamBookE = options.boolean("bamBookE");
            if (type == "GPEC2A" && !bamBookE) bad("GPEC2A requires Book E BAM recovery");
            const bool e39BookE = bamBookE && type == "E39";
            const bool e78BookE = bamBookE && type == "E78";
            if (e39BookE) {
                if (baud != 400000) bad("E39 Book E recovery requires 400 kbit/s");
            } else if (e78BookE) {
                if (baud != 200000) bad("E78 Book E recovery requires 200 kbit/s");
            } else if (bamBookE && type == "GPEC2A") {
                if (baud != 100000 && baud != 200000 && baud != 250000 && baud != 400000)
                    bad("GPEC2A Book E recovery requires 100, 200, 250, or 400 kbit/s");
            } else if (bamBookE && (type != "E92" || (baud != 200000 && baud != 100000))) {
                bad("E92 Book E recovery requires 200 or 100 kbit/s");
            }
            const auto sblSize = e39BookE ? sizeof(E39TinySbl) : e78BookE ? sizeof(E78TinySbl) : sizeof(E92TinySbl);
            const auto sblAddress = e39BookE ? E39SblAddress : e78BookE ? E78SblAddress : e92SblAddress;
            auto size = bamBookE ? uint32_t(sblSize) : options.u32("kernelSize");
            auto address = bamBookE ? sblAddress : options.u32("kernelAddress", 0x40000000, false);
            const uint32_t entry = type == "E39" ? 0x40008000 : type == "E78" ? 0x40014000 : 0x40010000;
            const uint32_t maximum = type == "E39" ? 0x10000 : type == "E78" ? 0xC000 : 0x20000;
            // Accept legacy padded uploads while updated clients load the
            // ECC-initializing kernel directly at its linked entry address.
            const uint32_t legacySize = mpc5566 ? 0x20000 : 0x3FFF0;
            const auto echoTimeout = options.number("bamEchoTimeoutMs", 1000, 20, false);
            if (!echoTimeout) bad("BAM echo timeout must be positive");
            if (!bamBookE) {
                if (address == entry) {
                    if (!size || size % 8 || size > maximum) bad("BAM kernel must fit its RAM region and be 8-byte aligned");
                } else if (address != 0x40000000 || size != legacySize) {
                    bad("BAM kernel address or size does not match the ECU profile");
                }
            }
            std::array<uint8_t, 8> key{};
            std::copy(password.begin(), password.end(), key.begin());
            bamCan = std::make_unique<BamCANAdapter>(bus, transport.client());
            ECUService_BAM::Options bamOptions;
            bamOptions.echoTimeoutMs = echoTimeout;
            bamOptions.vle = bamBookE;
            auto loader = std::make_unique<ECUService_BAM>(*bamCan,
                [this](uint32_t ms) { bamCan->delay(ms); }, bamOptions, key, address, size);
            bam = loader.get();
            ecu = std::move(loader);
        }
        else if (type == "E38") ecu = std::make_unique<ECUService_E38>(&transport, delay);
        else if (type == "E39") ecu = std::make_unique<ECUService_E39>(&transport, delay);
        else if (type == "E67") ecu = std::make_unique<ECUService_E67>(&transport, delay);
        else if (type == "E78") ecu = std::make_unique<ECUService_E78>(&transport, delay);
        else if (type == "E92") ecu = std::make_unique<ECUService_E92>(&transport, delay);
        else if (type == "GPEC2A") bad("GPEC2A requires Book E BAM recovery");
        else if (type == "GMCAN") ecu = std::make_unique<ECUService_GMCAN>(&transport, delay);
        else bad("unsupported ECU type");
    }
    bool finishBamLoad() {
        baud = 500000;
        bus.select(baud);
        bamKernelReady = bamCan->waitKernelReady(rx);
        if (!bamKernelReady)
            transport.failure = "BAM upload complete; ready response (ISO-TP 0x99 at 500000 bit/s) timed out";
        return bamKernelReady;
    }

};
// HTTPD owns the FIFO; CAN access is serialized with the socket task.
std::deque<std::unique_ptr<Instance>> instances;
JSON describe(const Instance &s) {
    auto result = object();
    cJSON_AddStringToObject(result.get(), "instanceId", s.id.c_str());
    cJSON_AddStringToObject(result.get(), "type", s.type.c_str());
    cJSON_AddNumberToObject(result.get(), "baudRate", s.baud);
    cJSON_AddNumberToObject(result.get(), "rxId", s.rx);
    cJSON_AddNumberToObject(result.get(), "txId", s.tx);
    cJSON_AddBoolToObject(result.get(), "extended", s.extended);
    return result;
}
esp_err_t reply(httpd_req_t *req, cJSON *json, const char *status = "200 OK") {
    std::unique_ptr<char, decltype(&cJSON_free)> text(cJSON_PrintUnformatted(json), cJSON_free);
    if (!text) throw std::bad_alloc();
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, text.get());
}
bool binaryResponseRequested(httpd_req_t *req) {
    char accept[96]{};
    return httpd_req_get_hdr_value_str(req,"Accept",accept,sizeof(accept))==ESP_OK &&
        strcasecmp(accept,"application/octet-stream")==0;
}
esp_err_t replyBinary(httpd_req_t *req,const std::vector<uint8_t> &payload) {
    httpd_resp_set_status(req,"200 OK");httpd_resp_set_type(req,"application/octet-stream");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_send(req,payload.empty()?"":reinterpret_cast<const char *>(payload.data()),payload.size());
}
// Keep the binary response alive once and hex-encode directly to the socket.
// A 4 KiB upload block otherwise needs an 8 KiB std::string, another 8 KiB
// cJSON string, and multiple growing JSON print buffers at the same time.
esp_err_t replyPayload(httpd_req_t *req,cJSON *metadata,const char *status,const std::vector<uint8_t> &payload) {
    std::unique_ptr<char,decltype(&cJSON_free)> text(cJSON_PrintUnformatted(metadata),cJSON_free);
    if(!text)throw std::bad_alloc();
    const size_t length=strlen(text.get());
    if(!length || text.get()[length-1]!='}')throw std::runtime_error("invalid response metadata");
    httpd_resp_set_status(req,status);httpd_resp_set_type(req,"application/json");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    char buffer[512];
    for (size_t offset = 0; offset < length - 1;) {
        const size_t count = std::min(sizeof(buffer), length - 1 - offset);
        if (httpd_resp_send_chunk(req, text.get() + offset, count) != ESP_OK) return ESP_FAIL;
        offset += count;
    }
    const char *field=length>2?",\"payload\":\"":"\"payload\":\"";
    if(httpd_resp_send_chunk(req,field,strlen(field))!=ESP_OK)return ESP_FAIL;
    static const char digits[]="0123456789abcdef";
    for(size_t offset=0;offset<payload.size();) {
        size_t count=std::min(sizeof(buffer)/2,payload.size()-offset);
        for(size_t i=0;i<count;++i) {auto byte=payload[offset+i];buffer[i*2]=digits[byte>>4];buffer[i*2+1]=digits[byte&15];}
        if(httpd_resp_send_chunk(req,buffer,count*2)!=ESP_OK)return ESP_FAIL;
        offset+=count;
    }
    if(httpd_resp_send_chunk(req,"\"}",2)!=ESP_OK)return ESP_FAIL;
    return httpd_resp_send_chunk(req,nullptr,0);
}
const char *ecuStatus(ECUServiceErrorCode code) {
    switch (code) {
    case ECU_SERVICE_ERROR_NONE: return "200 OK";
    case ECU_SERVICE_ERROR_TIMEOUT: return "504 Gateway Timeout";
    case ECU_SERVICE_ERROR_FUNCTION_UNDEFINED:
    case ECU_SERVICE_ERROR_FUNCTION_NOT_IMPLEMENTED: return "501 Not Implemented";
    default: return "422 Unprocessable Entity";
    }
}
const char *udsStatus(UDSStatus code) {
    switch (code) {
    case UDSStatus::Ok: return "200 OK";
    case UDSStatus::Timeout: return "504 Gateway Timeout";
    case UDSStatus::InvalidArgument: return "400 Bad Request";
    default: return "422 Unprocessable Entity";
    }
}
const char *udsName(UDSStatus code) {
    switch (code) {
    case UDSStatus::Ok: return "Ok";
    case UDSStatus::Timeout: return "Timeout";
    case UDSStatus::NegativeResponse: return "NegativeResponse";
    case UDSStatus::InvalidArgument: return "InvalidArgument";
    case UDSStatus::CompressionError: return "CompressionError";
    }
    return "Unknown";
}
ECUServiceErrorCode callECU(Instance &s, const std::string &method, const Args &a, cJSON *out, std::vector<uint8_t> *rawMemory = nullptr) {
    auto &ecu = *s.ecu;
    if (method == "ProbeKernel") {
        constexpr uint32_t kernelBaud = 500000;
        bus.select(kernelBaud);
        const bool running = s.uds.ProbeKernel();
        s.transport.reset();
        if (running) {
            s.baud = kernelBaud;
            if (s.bam) s.bamKernelReady = true;
        } else {
            // A failed send can leave a frame pending at the existing bitrate.
            if (s.baud == kernelBaud && !s.transport.failure.empty()) bus.stop();
            bus.select(s.baud);
        }
        s.transport.failure.clear();
        s.transport.clearDiagnostics();
        s.transport.clearFrames();
        cJSON_AddBoolToObject(out, "running", running);
        return ECU_SERVICE_ERROR_NONE;
    }
    if (method == "Connect") return ecu.Connect();
    if (method == "Disconnect") return ecu.Disconnect();
    if (method == "SuppressBroadcastMessages") return ecu.SuppressBroadcastMessages(a.boolean("suppress", false, true));
    if (method == "IncreaseCommunicationSpeed") return ecu.IncreaseCommunicationSpeed();
    if (method == "DecreaseCommunicationSpeed") return ecu.DecreaseCommunicationSpeed();
    if (method == "UnlockECU") return ecu.UnlockECU();
    if (method == "EnableProgrammingMode") {
        bool kernelReady = false;
        const auto code = ecu.EnableProgrammingMode(kernelReady);
        cJSON_AddBoolToObject(out, "kernelReady", kernelReady);
        return code;
    }
    if (method == "ExecuteMemory") {
        if (s.bam && !s.bamKernelReady) return ECU_SERVICE_ERROR_BAD_RESPONSE;
        return ecu.ExecuteMemory(a.u32("address"));
    }
    if (method == "ResetECU") return ecu.ResetECU();
    if (method == "QueryInformation") {
        ECUInformation info{};
        auto code = ecu.QueryInformation(&info);
        if (code == ECU_SERVICE_ERROR_NONE) {
            char vin[18]{}; memcpy(vin, info.ECUVin, 17);
            cJSON_AddStringToObject(out, "vin", vin);
            cJSON_AddStringToObject(out, "vinHex", hex(info.ECUVin, 17).c_str());
        }
        return code;
    }
    if (method == "ReadMemory" || method == "WriteMemory") {
        auto address = a.u32("address");
        std::vector<uint8_t> data;
        if (method == "ReadMemory") {
            auto length = a.number("length", maxBytes);
            if (!length) bad("length must be positive");
            data.resize(length);
        } else {
            data = a.bytes("data");
            if (data.empty()) bad("data must not be empty");
            if (a.get("length") && a.u32("length") != data.size()) bad("length must equal decoded data length");
        }
        if (uint64_t(address) + data.size() > (uint64_t(1) << 32)) bad("memory range overflows uint32 address space");
        auto code = method == "ReadMemory" ? ecu.ReadMemory(address, data.data(), data.size())
                                           : ecu.WriteMemory(address, data.data(), data.size());
        if (method == "ReadMemory" && code == ECU_SERVICE_ERROR_NONE) {
            if(rawMemory)*rawMemory=std::move(data);
            else cJSON_AddStringToObject(out, "data", hex(data.data(), data.size()).c_str());
        }
        return code;
    }
    throw APIError("404 Not Found", "unknown IECUService function");
}
UDSResponse callUDS(Instance &s, const std::string &method, const Args &a, cJSON *out) {
    auto &uds = s.uds;
    if (method == "Request") return uds.Request(a.u8("service"), a.bytes("payload", false), a.boolean("expectResponse", true));
    if (method == "DiagnosticSessionControl") return uds.DiagnosticSessionControl(a.u8("session"), a.boolean("suppressPositiveResponse"));
    if (method == "ECUReset") return uds.ECUReset(a.u8("resetType"), a.boolean("suppressPositiveResponse"));
    if (method == "ClearDiagnosticInformation") return uds.ClearDiagnosticInformation(a.number("dtcGroup", 0xFFFFFF, 0xFFFFFF, false));
    if (method == "ReadDTCInformation") return uds.ReadDTCInformation(a.u8("subFunction"), a.bytes("parameters", false));
    if (method == "ReadDataByIdentifier") return uds.ReadDataByIdentifier(a.identifiers());
    if (method == "ReadMemoryByAddress") return uds.ReadMemoryByAddress(a.u64("address"), a.u64("size"), a.u8("addressLength", 4, false), a.u8("sizeLength", 4, false));
    if (method == "ReadScalingDataByIdentifier") return uds.ReadScalingDataByIdentifier(a.u16("identifier"));
    if (method == "SecurityAccessRequestSeed") return uds.SecurityAccessRequestSeed(a.u8("level"), a.bytes("parameters", false));
    if (method == "SecurityAccessSendKey") return uds.SecurityAccessSendKey(a.u8("level"), a.bytes("key"));
    if (method == "CommunicationControl") return uds.CommunicationControl(a.u8("controlType"), a.u8("communicationType"), a.bytes("nodeIdentification", false), a.boolean("suppressPositiveResponse"));
    if (method == "Authentication") return uds.Authentication(a.u8("subFunction"), a.bytes("parameters", false), a.boolean("suppressPositiveResponse"));
    if (method == "ReadDataByPeriodicIdentifier") return uds.ReadDataByPeriodicIdentifier(a.u8("transmissionMode"), a.bytes("identifiers"));
    if (method == "DynamicallyDefineDataIdentifier") return uds.DynamicallyDefineDataIdentifier(a.u8("subFunction"), a.bytes("definition"));
    if (method == "TesterPresent") return uds.TesterPresent(a.boolean("suppressPositiveResponse"));
    if (method == "AccessTimingParameter") return uds.AccessTimingParameter(a.u8("subFunction"), a.bytes("parameters", false));
    if (method == "SecuredDataTransmission") return uds.SecuredDataTransmission(a.bytes("data"));
    if (method == "ControlDTCSetting") return uds.ControlDTCSetting(a.u8("settingType"), a.bytes("optionRecord", false), a.boolean("suppressPositiveResponse"));
    if (method == "ResponseOnEvent") return uds.ResponseOnEvent(a.u8("eventType"), a.bytes("eventWindow", false), a.boolean("suppressPositiveResponse"));
    if (method == "LinkControl") return uds.LinkControl(a.u8("controlType"), a.bytes("parameters", false), a.boolean("suppressPositiveResponse"));
    if (method == "WriteDataByIdentifier") return uds.WriteDataByIdentifier(a.u16("identifier"), a.bytes("data"));
    if (method == "InputOutputControlByIdentifier") return uds.InputOutputControlByIdentifier(a.u16("identifier"), a.u8("controlParameter"), a.bytes("controlState", false));
    if (method == "RoutineControl") return uds.RoutineControl(a.u8("routineType"), a.u16("routineIdentifier"), a.bytes("optionRecord", false));
    if (method == "QueueEraseFlashBlock") return uds.QueueEraseFlashBlock(a.u8("blockId"));
    if (method == "RequestDownload") return uds.RequestDownload(a.u64("address"), a.u64("size"), a.u8("dataFormatIdentifier", 0x10, false), a.u8("addressLength", 4, false), a.u8("sizeLength", 4, false));
    if (method == "RequestUpload") return uds.RequestUpload(a.u64("address"), a.u64("size"), a.u8("dataFormatIdentifier", 0x10, false), a.u8("addressLength", 4, false), a.u8("sizeLength", 4, false));
    if (method == "TransferData") return uds.TransferData(a.u8("blockSequenceCounter"), a.bytes("data", false));
    if (method == "RequestTransferExit") return uds.RequestTransferExit(a.bytes("parameters", false));
    if (method == "RequestFileTransfer") return uds.RequestFileTransfer(a.u8("modeOfOperation"), a.bytes("parameters"));
    if (method == "WriteMemoryByAddress") return uds.WriteMemoryByAddress(a.u64("address"), a.bytes("data"), a.u8("addressLength", 4, false), a.u8("sizeLength", 4, false));
    if (method == "GetFlashLayout") {
        // Main-array erase block IDs and lengths from the MPC kernels' flash drivers.
        s.flashBlocks.clear();
        uint32_t address = 0;
        auto append = [&](unsigned count, uint32_t length) {
            while (count-- != 0) {
                UDSFlashBlock block{};
                block.id = static_cast<uint8_t>(s.flashBlocks.size());
                block.address = address;
                block.length = length;
                s.flashBlocks.push_back(block);
                address += length;
            }
        };
        if (s.type == "E38" || s.type == "E67") {
            append(8, 0x2000);
            append(30, 0x10000);
            append(8, 0x2000);
        } else if (s.type == "E39" || s.type == "E78") {
            append(1, 0x4000);
            append(2, 0xC000);
            append(1, 0x4000);
            append(2, 0x10000);
            append(22, 0x20000);
        } else if (s.type == "E92" || s.type == "GPEC2A") {
            append(8, 0x4000);
            append(2, 0x10000);
            append(2, 0x20000);
            append(2, 0x40000);
            append(6, 0x80000);
        } else {
            bad("flash layout requires a supported ECU profile");
        }

        auto *array = cJSON_AddArrayToObject(out, "blocks");
        for (const auto &block : s.flashBlocks) {
            auto item = object();
            cJSON_AddNumberToObject(item.get(), "id", block.id);
            cJSON_AddNumberToObject(item.get(), "address", block.address);
            cJSON_AddNumberToObject(item.get(), "length", block.length);
            cJSON_AddItemToArray(array, item.release());
        }
        return {};
    }
    if (method == "GetFlashBlockMap") {
        std::vector<UDSFlashBlock> blocks;
        auto result = uds.GetFlashBlockMap(blocks);
        if (result.Ok()) s.flashBlocks = blocks;
        else s.flashBlocks.clear();
        auto *array = cJSON_AddArrayToObject(out, "blocks");
        if (result.Ok()) for (const auto &block : blocks) {
            auto item = object();
            cJSON_AddNumberToObject(item.get(), "id", block.id);
            cJSON_AddNumberToObject(item.get(), "address", block.address);
            cJSON_AddNumberToObject(item.get(), "length", block.length);
            cJSON_AddStringToObject(item.get(), "sha256", hex(block.sha256.data(), block.sha256.size()).c_str());
            cJSON_AddItemToArray(array, item.release());
        }
        return result;
    }
    if (method == "UsesLZ4Compression") {
        cJSON_AddBoolToObject(out, "value", uds.UsesLZ4Compression()); return {};
    }
    if (method == "MaximumBlockLength") {
        cJSON_AddNumberToObject(out, "value", uds.MaximumBlockLength()); return {};
    }
    throw APIError("404 Not Found", "unknown UDS function");
}
std::string path(httpd_req_t *req) {
    std::string uri(req->uri);
    return uri.substr(0, uri.find('?'));
}
std::string filePath(const std::string &uri, const WebSite &site = flasherSite) {
    try { return storage_path(uri, site.folder); }
    catch (const std::invalid_argument &e) { bad(e.what()); }
}
const char *mime(const std::string &p) {
    auto dot = p.rfind('.'); auto ext = dot == std::string::npos ? "" : p.substr(dot);
    if (ext == ".html") return "text/html; charset=utf-8";
    if (ext == ".js") return "text/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".json" || ext == ".map") return "application/json";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".ico") return "image/x-icon";
    if (ext == ".wasm") return "application/wasm";
    if (ext == ".woff2") return "font/woff2";
    return "application/octet-stream";
}
esp_err_t serve(httpd_req_t *req, const std::string &uri) {
    auto name = filePath(uri, request_site(req));
    std::unique_ptr<FILE, decltype(&fclose)> file(fopen(name.c_str(), "rb"), fclose);
    if (!file) {
        char accepted[256]{};
        bool gzip = httpd_req_get_hdr_value_str(req, "Accept-Encoding", accepted, sizeof(accepted)) == ESP_OK && strstr(accepted, "gzip");
        if (gzip) {
            file.reset(fopen((name + ".gz").c_str(), "rb"));
            if (file) httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
        }
    }
    if (!file) throw APIError("404 Not Found", "file not found");
    httpd_resp_set_type(req, mime(name));
    httpd_resp_set_hdr(req, "Vary", "Accept-Encoding");
    char chunk[2048]; size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), file.get())))
        if (httpd_resp_send_chunk(req, chunk, n) != ESP_OK) return ESP_FAIL;
    if (ferror(file.get())) return ESP_FAIL;
    return httpd_resp_send_chunk(req, nullptr, 0);
}
esp_err_t handle(httpd_req_t *req) {
    auto uri = path(req);
    if (!request_site(req).flasherApi) {
        if(req->method != HTTP_GET || uri.rfind("/api/",0)==0)
            throw APIError("404 Not Found", "unknown endpoint");
        return serve(req,uri);
    }
    if (req->method == HTTP_GET) {
        if (uri == "/api/instances") {
            auto out = object(); auto *array = cJSON_AddArrayToObject(out.get(), "instances");
            for (const auto &s : instances) cJSON_AddItemToArray(array, describe(*s).release());
            cJSON_AddNumberToObject(out.get(), "activeBaudRate", bus.baud());
            return reply(req, out.get());
        }
        if (uri.rfind("/api/", 0) == 0) throw APIError("404 Not Found", "unknown endpoint");
        return serve(req, uri);
    }
    const bool binary = binaryRequest(req);
    auto json = binary ? queryParameters(req) : body(req); Args a{json.get()};
    if (uri == "/api/open") {
        auto type = a.string("type");
        auto baud = a.u32("baudRate");
        if (!CANBus::supported(baud)) bad("unsupported CAN baud rate");
        bool extended = a.boolean("extended");
        auto maxId = extended ? 0x1FFFFFFFu : 0x7FFu;
        auto rx = a.number("rxId", maxId, 0x7E8, false), tx = a.number("txId", maxId, 0x7E0, false);
        if (rx == tx) bad("rxId and txId must differ");
        auto timeout = a.number("responseTimeoutMs", 60000, 500, false);
        auto pending = a.number("responsePendingTimeoutMs", 60000, 5000, false);
        if (!timeout || !pending) bad("timeouts must be positive");
        std::string id;
        do {
            char text[17]; snprintf(text, sizeof(text), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
            id = text;
        } while (std::any_of(instances.begin(), instances.end(), [&](const auto &s) { return s->id == id; }));
        auto s = std::make_unique<Instance>(id, type, baud, rx, tx, extended, timeout, pending, a);
        bus.select(baud); // failed opens never evict a valid session
        auto out = describe(*s);
        if (instances.size() == 8) {
            cJSON_AddStringToObject(out.get(), "evictedInstanceId", instances.front()->id.c_str());
            instances.pop_front();
        } else cJSON_AddNullToObject(out.get(), "evictedInstanceId");
        instances.push_back(std::move(s));
        return reply(req, out.get(), "201 Created");
    }
    if (uri == "/api/close") {
        auto id = a.string("instanceId");
        auto it = std::find_if(instances.begin(), instances.end(), [&](const auto &s) { return s->id == id; });
        if (it == instances.end()) throw APIError("404 Not Found", "unknown or evicted instanceId");
        instances.erase(it);
        if (!bus.manager.hasClients()) bus.stop();
        auto out = object(); cJSON_AddBoolToObject(out.get(), "closed", true);
        return reply(req, out.get());
    }
    const std::string prefix = "/api/instances/";
    if (uri.rfind(prefix, 0) != 0) throw APIError("404 Not Found", "unknown endpoint");
    auto slash = uri.find('/', prefix.size());
    if (slash == std::string::npos) throw APIError("404 Not Found", "missing function path");
    auto id = uri.substr(prefix.size(), slash - prefix.size());
    auto it = std::find_if(instances.begin(), instances.end(), [&](const auto &s) { return s->id == id; });
    if (it == instances.end()) throw APIError("404 Not Found", "unknown or evicted instanceId");
    auto rest = uri.substr(slash + 1); slash = rest.find('/');
    if (slash == std::string::npos) throw APIError("404 Not Found", "expected ecu/Function or uds/Function");
    auto family = rest.substr(0, slash), method = rest.substr(slash + 1);
    if (family != "ecu" && family != "uds" && !(family == "flash" && method == "block") && !(family == "sbl" && method == "LoadKernel") && !(family == "kernel" && method == "Load")) throw APIError("404 Not Found", "unknown service family");
    auto &s = **it;
    bus.select(s.baud);
    bus.clear();
    s.transport.clearFrames();
    if (s.bam) s.bam->ClearFailure();
    s.transport.reset(); s.transport.failure.clear(); s.transport.clearDiagnostics();
    // Generic ECU calls retain their conservative pacing. Dedicated kernel
    // upload and UDS flash streaming use the peer's negotiated STmin.
    s.transport.minimumSeparationUs = family == "ecu" ? 1000 : 0;
    auto out = object(); cJSON_AddStringToObject(out.get(), "instanceId", s.id.c_str());
    const char *status;
    std::vector<uint8_t> responsePayload;
    bool hasPayload=false,hasRawMemory=false;
    bool closeAfterReply = false;
    const bool wantBinary=binaryResponseRequested(req);
    try {
        if (family == "sbl") {
            if (!s.bamBookE || !binary) bad("LoadKernel requires a Book E recovery session and a binary kernel");
            const auto capacity = s.type == "E39" ? E39SblKernelCapacity :
                s.type == "E78" ? E78SblKernelCapacity : 0x10000u;
            if (!req->content_len || req->content_len > capacity)
                bad(s.type + " Book E kernel must fit in " + std::to_string(capacity / 1024) + " KiB");

            std::vector<uint8_t> kernelBuffer(std::min(size_t(4096), size_t(req->content_len)));
            size_t kernelOffset = 0, bufferedBytes = kernelBuffer.size();
            readBinary(req, kernelBuffer.data(), bufferedBytes);
            auto readKernel = [&](size_t offset, uint8_t *dest, size_t count) {
                if (offset == kernelOffset + bufferedBytes) {
                    kernelOffset = offset;
                    bufferedBytes = std::min(kernelBuffer.size(), req->content_len - offset);
                    readBinary(req, kernelBuffer.data(), bufferedBytes);
                }
                std::copy_n(kernelBuffer.data() + (offset - kernelOffset), count, dest);
            };
            if (s.bamAutobaud) {
                // The ROM detects bitrate from this frame before enabling CAN.
                // It may neither ACK nor echo the frame.
                s.bamCan->Send({0x000, 0}, {}, 0);
                s.transport.delay(20);
            }
            const auto result = s.bam->LoadBookEKernel(req->content_len, readKernel);
            const bool ready = result.complete && s.finishBamLoad();
            const auto &stats = s.bamCan->stats();
            cJSON_AddBoolToObject(out.get(), "ok", ready);
            cJSON_AddStringToObject(out.get(), "stage", result.sblLoaded ? "Book E kernel ready" : "BAM SBL upload");
            cJSON_AddNumberToObject(out.get(), "frames", result.frames);
            cJSON_AddNumberToObject(out.get(), "bytes", result.frames * 8);
            cJSON_AddBoolToObject(out.get(), "restartUpload", result.restartUpload);
            cJSON_AddNumberToObject(out.get(), "streamCanId", 0x011);
            cJSON_AddNumberToObject(out.get(), "sblEchoCanId", 0x031);
            cJSON_AddNumberToObject(out.get(), "sblEchoedFrames", result.echoed);
            cJSON_AddNumberToObject(out.get(), "sblEchoedBytes", result.echoed * 8);
            cJSON_AddNumberToObject(out.get(), "canAckedFrames", stats.acked);
            cJSON_AddNumberToObject(out.get(), "canTxFailedFrames", stats.failed);
            cJSON_AddNumberToObject(out.get(), "canTxTimedOutFrames", stats.timedOut);
            cJSON_AddStringToObject(out.get(), "lastCanTxStatus", CANBus::txStatusName(stats.last.status));
            cJSON_AddNumberToObject(out.get(), "canTxErrorCounter", stats.last.txErrors);
            cJSON_AddNumberToObject(out.get(), "canRxErrorCounter", stats.last.rxErrors);
            cJSON_AddNumberToObject(out.get(), "canBusErrors", stats.last.busErrors);
            cJSON_AddNumberToObject(out.get(), "cadenceUs", 0);
            cJSON_AddNumberToObject(out.get(), "maxGapUs", stats.maxGapUs);
            status = ready ? "200 OK" : "502 Bad Gateway";
        } else if (family == "kernel") {
            if (s.bam || !binary) bad("Load requires a stock programming session and a binary kernel");
            const auto address = a.u32("address");
            const auto length = a.u32("length");
            const bool mpc561 = s.type == "E38" || s.type == "E67";
            const uint32_t entry = mpc561 ? 0x00240000 : s.type == "E39" ? 0x40008000 :
                s.type == "E78" ? 0x40014000 : s.type == "E92" ? 0x40010000 : 0;
            const uint32_t capacity = s.type == "E39" ? 0x10000 : s.type == "E78" ? 0xC000 : 0x20000;
            if (!entry || address != entry || !length || length > capacity || req->content_len != length)
                bad("stock kernel address or size does not match the ECU profile");

            constexpr size_t chunkSize = 2048 - 6;
            std::vector<uint8_t> buffer(std::min(size_t(length), chunkSize));
            size_t remaining = length;
            auto code = ECU_SERVICE_ERROR_NONE;
            const auto started = esp_timer_get_time();
            const char *stage = "kernel upload";
            while (remaining && code == ECU_SERVICE_ERROR_NONE && s.transport.failure.empty()) {
                const size_t count = (remaining - 1) % chunkSize + 1;
                const size_t offset = remaining - count;
                readBinary(req, buffer.data(), count);
                code = s.ecu->WriteMemory(address + offset, buffer.data(), count);
                if (code == ECU_SERVICE_ERROR_NONE && s.transport.failure.empty())
                    remaining = offset;
            }
            if (code == ECU_SERVICE_ERROR_NONE && s.transport.failure.empty()) {
                stage = "start kernel";
                code = s.ecu->ExecuteMemory(address);
            }
            const bool ready = code == ECU_SERVICE_ERROR_NONE && s.transport.failure.empty();
            cJSON_AddBoolToObject(out.get(), "ok", ready);
            cJSON_AddNumberToObject(out.get(), "errorCode", code);
            cJSON_AddNumberToObject(out.get(), "bytes", length - remaining);
            cJSON_AddNumberToObject(out.get(), "durationMs", (esp_timer_get_time() - started) / 1000.0);
            cJSON_AddStringToObject(out.get(), "stage", ready ? "kernel ready" : stage);
            status = ecuStatus(code);
            closeAfterReply = !ready;
        } else if (family == "flash") {
            if (!binary) throw APIError("415 Unsupported Media Type", "flash block requires application/octet-stream");
            auto blockId = a.u8("blockId");
            auto address = a.u32("address");
            auto length = a.u32("length");
            if (!length || length > 0x100000 || length % 8 || req->content_len != length)
                bad("binary body must equal a complete aligned flash block, at most 1 MiB");
            if (s.type != "E38" && s.type != "E39" && s.type != "E67" && s.type != "E78" && s.type != "E92" && s.type != "GPEC2A")
                bad("block streaming requires a supported ECU profile");
            auto limit = (s.type == "E38" || s.type == "E67") ? 0x200000u : (s.type == "E78" || s.type == "E39") ? 0x300000u : 0x400000u;
            if (uint64_t(address) + length > limit) bad("flash block outside ECU firmware address space");
            auto block = std::find_if(s.flashBlocks.begin(), s.flashBlocks.end(), [&](const auto &b) {
                return b.id == blockId && b.address == address && b.length == length;
            });
            if (block == s.flashBlocks.end()) throw APIError("409 Conflict", "request the flash block map before uploading a matching block");
            const auto started = esp_timer_get_time();
            auto result = flashStream(s.uds, s.transport, {blockId, address, length},
                [&](uint8_t *data, size_t count) { readBinary(req, data, count); },
                [&](uint32_t ms) { s.transport.delay(ms); },
                [] { return esp_timer_get_time(); },
                [&] { if (!s.transport.failure.empty()) throw APIError("502 Bad Gateway", s.transport.failure); },
                [&] { return s.transport.recoverInitialFlowControlTimeout(); });
            cJSON_AddBoolToObject(out.get(), "ok", result.response.Ok());
            cJSON_AddStringToObject(out.get(), "status", udsName(result.response.status));
            cJSON_AddNumberToObject(out.get(), "negativeResponseCode", result.response.negativeResponseCode);
            cJSON_AddStringToObject(out.get(), "stage", result.stage.c_str());
            if (!result.transportError.empty()) {
                cJSON_AddBoolToObject(out.get(), "transportError", true);
                cJSON_AddStringToObject(out.get(), "error", result.transportError.c_str());
            }
            cJSON_AddNumberToObject(out.get(), "bytes", result.bytes);
            cJSON_AddNumberToObject(out.get(), "transfers", result.transfers);
            cJSON_AddNumberToObject(out.get(), "retries", result.retries);
            cJSON_AddBoolToObject(out.get(), "compressed", result.compressed);
            cJSON_AddBoolToObject(out.get(), "eraseCompleted", result.eraseCompleted);
            cJSON_AddNumberToObject(out.get(), "durationMs", (esp_timer_get_time() - started) / 1000.0);
            if (!result.response.Ok()) {
                httpd_resp_set_hdr(req, "Connection", "close");
                reply(req, out.get(), result.transportError.empty() ? udsStatus(result.response.status) : "502 Bad Gateway");
                return ESP_FAIL; // An early failure may leave unread upload bytes.
            }
            return reply(req, out.get());
        } else if (family == "ecu") {
            ECUServiceErrorCode code;
            if (binary) {
                if (method != "WriteMemory") throw APIError("415 Unsupported Media Type", "binary ECU requests require WriteMemory");
                auto address = a.u32("address");
                if (!req->content_len || uint64_t(address) + req->content_len > (uint64_t(1) << 32)) bad("invalid binary write range");
                if (a.get("length") && a.u32("length") != req->content_len) bad("binary write length mismatch");
                auto data = binaryChunk(req);
                code = s.ecu->WriteMemory(address, data.data(), data.size());
            } else {
                const bool rawMemory=wantBinary && method=="ReadMemory";
                code=callECU(s,method,a,out.get(),rawMemory?&responsePayload:nullptr);
                hasRawMemory=rawMemory && code==ECU_SERVICE_ERROR_NONE;
            }
            if (method == "WriteMemory" && s.bam && !s.bamBookE && code == ECU_SERVICE_ERROR_NONE &&
                s.bam->DownloadComplete() && !s.finishBamLoad())
                code = ECU_SERVICE_ERROR_TIMEOUT;
            cJSON_AddBoolToObject(out.get(), "ok", code == ECU_SERVICE_ERROR_NONE);
            cJSON_AddNumberToObject(out.get(), "errorCode", code); status = ecuStatus(code);
            cJSON_AddStringToObject(out.get(), "function", method.c_str());
            if (code != ECU_SERVICE_ERROR_NONE && s.transport.lastRequestService) {
                cJSON_AddNumberToObject(out.get(), "requestService", s.transport.lastRequestService);
                cJSON_AddNumberToObject(out.get(), "requestSubfunction", s.transport.lastRequestSubfunction);
                cJSON_AddNumberToObject(out.get(), "responseService", s.transport.lastResponseService);
                if (s.transport.hasNegativeResponse)
                    cJSON_AddNumberToObject(out.get(), "negativeResponseCode", s.transport.negativeResponseCode);
            }
        } else {
            UDSResponse result;
            if (binary) {
                if (method != "TransferData") throw APIError("415 Unsupported Media Type", "binary UDS requests require TransferData");
                auto sequence = a.u8("blockSequenceCounter");
                auto data = binaryChunk(req);
                result = s.uds.TransferData(sequence, data.data(), data.size());
            } else result = callUDS(s, method, a, out.get());
            cJSON_AddBoolToObject(out.get(), "ok", result.Ok());
            cJSON_AddStringToObject(out.get(), "status", udsName(result.status));
            cJSON_AddNumberToObject(out.get(), "negativeResponseCode", result.negativeResponseCode);
            responsePayload=std::move(result.payload);hasPayload=true;
            status = udsStatus(result.status);
        }
    } catch (const APIError &) { throw; }
      catch (...) {
        // Upstream temporary callbacks can capture stack variables. Destroy the
        // session if an unexpected exception unwinds past their unregister call.
        instances.erase(it); throw;
    }
    const auto &failure = s.bam && !s.bam->Failure().empty() ? s.bam->Failure() : s.transport.failure;
    if (!failure.empty()) {
        cJSON_AddBoolToObject(out.get(), "transportError", true);
        cJSON_AddStringToObject(out.get(), "error", failure.c_str());
        cJSON_ReplaceItemInObjectCaseSensitive(out.get(), "ok", cJSON_CreateBool(false));
        status = "502 Bad Gateway";
    }
    if (closeAfterReply) {
        httpd_resp_set_hdr(req, "Connection", "close");
        reply(req, out.get(), status);
        return ESP_FAIL;
    }
    if(wantBinary && !strcmp(status,"200 OK") &&
       (hasRawMemory || (hasPayload && !cJSON_HasObjectItem(out.get(),"blocks") && !cJSON_HasObjectItem(out.get(),"value"))))
        return replyBinary(req,responsePayload);
    if(hasPayload)return replyPayload(req,out.get(),status,responsePayload);
    return reply(req, out.get(), status);
}
esp_err_t handler(httpd_req_t *req) {
    try { return handle(req); }
    catch (const std::exception &e) {
        auto *api = dynamic_cast<const APIError *>(&e);
        auto out = object();
        cJSON_AddBoolToObject(out.get(), "ok", false);
        cJSON_AddStringToObject(out.get(), "error", e.what());
        // Close on rejected bodies so unread bytes cannot become the next request.
        httpd_resp_set_hdr(req, "Connection", "close");
        auto result = reply(req, out.get(), api ? api->status : "500 Internal Server Error");
        return result == ESP_OK ? ESP_FAIL : result;
    }
}
}
httpd_handle_t start_api(void (*registerExtensions)(httpd_handle_t, const WebSite &), const WebSite &site) {
    start_http_dispatch();
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.stack_size = 8192;
    config.max_uri_handlers = 16;
    config.max_open_sockets = 5;
    if(!site.flasherApi)config.ctrl_port += 1;
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;
    config.lru_purge_enable = true;
    httpd_handle_t server = nullptr;
    ESP_ERROR_CHECK(start_bound_http_server(&server, &config, site.address));
    if (registerExtensions) registerExtensions(server, site);
    httpd_uri_t get{}; get.uri = "/*"; get.method = HTTP_GET; get.handler = [](httpd_req_t *req) {return dispatch_http(req,handler);};
    httpd_uri_t post{}; post.uri = "/*"; post.method = HTTP_POST; post.handler = [](httpd_req_t *req) {return dispatch_http(req,handler);};
    get.user_ctx = post.user_ctx = const_cast<WebSite *>(&site);
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &get));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &post));
    return server;
}
