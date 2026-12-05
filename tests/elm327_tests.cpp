#include "elm327_handler.h"
#include "slcan_handler.h"
#include <cassert>
#include <iostream>
using namespace EmbeddedIOServices;
int64_t fakeTime = 0;
int64_t esp_timer_get_time() { return fakeTime; }
class Bytes : public ICommunicationService {
public:
    std::string output;
    void Send(const void *p, size_t n) override { output.append(static_cast<const char *>(p), n); }
    std::string input(const std::string &text) {
        output.clear(); assert(Receive(text.data(), text.size()) == text.size()); return output;
    }
};
struct Fixture {
    std::vector<CANServiceManager::Frame> sent;
    bool fail = false, configurationFails = false, silent = false;
    unsigned confirmations = 0;
    uint32_t baud = 0;
    CANServiceShim hardware;
    CANServiceManager manager;
    Bytes bytes;
    std::shared_ptr<CANServiceManager::Client> client;
    CommunicationHandler_ELM327 elm;
    Fixture() : hardware([this](auto id, auto data, auto length, auto done) {
        if (fail) throw std::runtime_error("TX error");
        sent.push_back({id,data,length}); if (done) { ++confirmations; done(); }
    }), manager(hardware), client(manager.CreateCANService()),
    elm(bytes, client, [this](uint32_t rate, bool listen) {
        if (configurationFails) throw std::runtime_error("driver error"); baud=rate; silent=listen;
    }, [] { return "T:00 R:00 F:500"; }) {
        assert(bytes.input("ATE0\r") == "ATE0\r\nOK\r\n\r\n>");
        assert(bytes.input("ATL0\r") == "OK\r\r>");
        assert(bytes.input("ATSP6\r") == "OK\r\r>");
    }
    void receive(uint32_t id, std::initializer_list<uint8_t> payload, uint8_t flags = 0) {
        CANData_t data{}; std::copy(payload.begin(), payload.end(), data.Data);
        hardware.Receive({id,flags},data,payload.size()); elm.poll();
    }
    void advance(unsigned ms) { fakeTime+=int64_t(ms)*1000; elm.poll(); }
};
void terminal() {
    Fixture f;
    assert(f.bytes.input("a t i\r") == "ELM327 v2.3\r\r>");
    assert(f.bytes.input("AT@1\r")=="WiCAN ECU Flasher\r\r>");
    assert(f.bytes.input("AT@2\r")=="WICANECU0001\r\r>");
    assert(f.bytes.input("ATI\r\r")=="ELM327 v2.3\r\r>ELM327 v2.3\r\r>");
    for (auto cmd : {"ATSP1\r","ATSP5\r","ATSPF\r","ATFOO\r","ATSTGG\r","ATSH\r","ATCRA12\r","ATFCSM1\r","ATFCSM3\r","ATFCSM9\r","ATPB8100\r","ATPB8110\r","0G\r"})
        assert(f.bytes.input(cmd)=="?\r\r>");
    assert(f.bytes.input(std::string(200,'A')+"\rATI\r")=="?\r\r>ELM327 v2.3\r\r>");
    assert(f.bytes.input("ATI\n\r")=="ELM327 v2.3\r\r>");
    assert(f.bytes.input(std::string("AT")+char(0xff)+char(0xfe)+"I\r")=="ELM327 v2.3\r\r>");
    assert(f.bytes.input("ATI\bI\r")=="ELM327 v2.3\r\r>");
    f.bytes.input("ATZ\r");
    assert(f.bytes.output=="ELM327 v2.3\r\n\r\n>");
    assert(f.bytes.input("ATI\r")=="ATI\r\nELM327 v2.3\r\n\r\n>");
    f.elm.reset(); f.bytes.input("AT"); f.elm.reset();
    assert(f.bytes.input("I\r")=="I\r\n?\r\n\r\n>");
}
void diagnostics() {
    Fixture f;
    assert(f.bytes.input("ATIA\r")=="N\r\r>");
    assert(f.bytes.input("01") == ""); assert(f.bytes.input("001\r")=="");
    assert(f.sent.back().identifier.CANIdentifier==0x7df && f.sent.back().length==8);
    assert(f.sent.back().data.Data[0]==2 && f.sent.back().data.Data[1]==1 && f.confirmations==1);
    f.receive(0xc9,{2,0x41,0x00}); assert(f.bytes.output.empty());
    f.receive(0x7e8,{6,0x41,0,0xbe,0x1f,0xa8,0x13,0});
    assert(f.bytes.output=="41 00 BE 1F A8 13\r\r>");
    assert(f.bytes.input("ATIA\r")=="Y\r\r>");
    assert(f.bytes.input("ATDPN\r")=="6\r\r>");
    assert(f.bytes.input("ATDP\r")=="ISO 15765-4 (CAN 11/500)\r\r>");
    f.bytes.input("ATH1\rATS0\rATD1\rATSH7E0\rATV1\r");
    f.bytes.input("1AC91\r"); assert(f.sent.back().length==3 && f.sent.back().identifier.CANIdentifier==0x7e0);
    f.receive(0x7e8,{6,0x5a,0xc9,0,1,2,3,0xaa});
    assert(f.bytes.output=="7E88065AC900010203AA\r\r>");
    f.bytes.input("ATH0\rATS1\rATAT0\rATST01\r");
    f.bytes.input("0100\r");f.advance(4);assert(f.bytes.output=="NO DATA\r\r>");
    f.bytes.input("ATC0\rATR0\r");auto done=f.confirmations;
    assert(f.bytes.input("0100\r")=="\r>"); assert(f.confirmations==done);
    f.bytes.input("ATC1\rATR1\r");f.fail=true;
    assert(f.bytes.input("0100\r")=="CAN ERROR\r\r>");f.fail=false;
    f.configurationFails=true;assert(f.bytes.input("0100\r")=="CAN ERROR\r\r>");
}
void filtersAndMonitor() {
    Fixture f;
    f.bytes.input("ATH1\rATD1\rATCRA7EX\rATFTE8\rATMA\r");assert(f.silent);
    f.receive(0x7e9,{1,2});assert(f.bytes.output=="OK\r\r>OK\r\r>OK\r\r>OK\r\r>");
    f.bytes.output.clear();f.receive(0x7e8,{1,2});assert(f.bytes.output=="7E8 2 01 02\r");
    assert(f.bytes.input("x\r")=="STOPPED\r\r>");
    f.bytes.input("ATFT\rATCRA\rATCSM0\rATMA\r");assert(!f.silent);
    f.bytes.output.clear();f.receive(0x18daf110,{0xaa,0xbb},1);
    assert(f.bytes.output=="18 DA F1 10 2 AA BB\r");
    assert(f.bytes.input("\r")=="STOPPED\r\r>");
    f.bytes.input("ATCF0C0\rATCM7F0\rATMA\r");f.bytes.output.clear();
    f.receive(0xc9,{1});f.receive(0xd0,{2});assert(f.bytes.output=="0C9 1 01\r");
    f.bytes.input("\r");f.bytes.input("ATCRA\rATFTE8\rATMA\r");f.bytes.output.clear();
    f.receive(0x7e9,{},2);f.receive(0x7e8,{},2);assert(f.bytes.output=="7E8 0 RTR\r");
    f.bytes.input("\r");f.bytes.input("ATCRA7E8\rATMA\r");f.bytes.output.clear();
    for(unsigned i=0;i<300;++i)f.hardware.Receive({0x7e8,0},{},0);
    f.elm.poll();assert(f.bytes.output=="BUFFER FULL\r\r>");
}
void multiframe() {
    Fixture f;
    f.bytes.input("09022\r");
    f.receive(0x7e8,{0x10,10,0x49,2,1,0x41,0x42,0x43});
    assert(f.sent.back().identifier.CANIdentifier==0x7e0 && f.sent.back().data.Data[0]==0x30);
    f.receive(0x7e8,{0x21,0x44,0x45,0x46,0x47,0xaa,0xaa,0xaa});
    assert(f.bytes.output=="00A\r0: 49 02 01 41 42 43\r1: 44 45 46 47\r\r>");
    f.bytes.input("09022\r");f.receive(0x7e8,{0x10,10,0x49,2,1,0x41,0x42,0x43});
    f.receive(0x7e8,{0x22,1,2,3,4});assert(f.bytes.output.find("CAN ERROR\r\r>")!=std::string::npos);
    f.bytes.input("ATAT0\rATST01\r0902\r");f.receive(0x7e8,{0x10,10,0x49,2,1,0x41,0x42,0x43});f.advance(4);
    assert(f.bytes.output.find("CAN ERROR\r\r>")!=std::string::npos);
    f.bytes.input("ATSTFF\r22F1901\r");
    f.receive(0x7e8,{3,0x7f,0x22,0x78});f.advance(1100);assert(f.bytes.output.find("NO DATA")==std::string::npos);
    f.receive(0x7e8,{4,0x62,0xf1,0x90,0x42});assert(f.bytes.output.find("62 F1 90 42\r\r>")!=std::string::npos);
    f.bytes.input("ATCRA7E8\rATCERF1\rATCEA10\r22F1901\r");
    assert(f.sent.back().data.Data[0]==0x10 && f.sent.back().data.Data[1]==3);
    f.receive(0x7e8,{0xf1,3,0x7f,0x22,0x78});f.advance(1100);
    f.receive(0x7e8,{0xf1,4,0x62,0xf1,0x90,0x44});assert(f.bytes.output.find("62 F1 90 44\r\r>")!=std::string::npos);
}
void interleavedAndBoundedResponses() {
    Fixture f;
    f.bytes.input("09023\r");
    f.receive(0x7e8,{0x10,10,0x49,2,1,0x41,0x42,0x43});
    f.receive(0x7e9,{2,0x49,2});
    assert(f.bytes.output.find('>') == std::string::npos);
    f.receive(0x7e8,{0x21,0x44,0x45,0x46,0x47});
    assert(f.bytes.output == "00A\r0: 49 02 01 41 42 43\r49 02\r1: 44 45 46 47\r\r>");
    // The caller can deliberately request fewer frames than a whole response.
    f.bytes.input("09021\r");
    f.receive(0x7e8,{0x10,10,0x49,2,1,0x41,0x42,0x43});
    assert(f.bytes.output == "00A\r0: 49 02 01 41 42 43\r\r>");
    f.receive(0x7e8,{0x21,0x44,0x45,0x46,0x47});
    assert(f.bytes.output == "00A\r0: 49 02 01 41 42 43\r\r>");
    // Valid PCI length is required before sending any automatic flow control.
    f.bytes.input("0902\r"); auto sent=f.sent.size();
    f.receive(0x7e8,{0x10,7,0x49,2,1,0x41,0x42,0x43});
    assert(f.sent.size()==sent && f.bytes.output.empty());
    f.bytes.input("x\r");
}
void transmitAndFlowModes() {
    Fixture f;
    f.bytes.input("ATSH7E0\rATAL\r00112233445566771\r");
    assert(f.sent.back().data.Data[0]==0x10 && f.sent.back().data.Data[1]==8);
    f.receive(0x7e8,{0x30,0,2});auto n=f.sent.size();f.advance(1);assert(f.sent.size()==n);
    f.advance(1);assert(f.sent.back().data.Data[0]==0x21 && f.sent.back().data.Data[1]==0x66 && f.sent.back().data.Data[2]==0x77);
    f.receive(0x7e8,{1,0x40});assert(f.bytes.output.find("40\r\r>")!=std::string::npos);
    f.bytes.input("ATFCSH700\rATFCSD300200\rATFCSM9\r01001\r");
    f.receive(0x7e8,{2,0x41,0});assert(f.sent.back().identifier.CANIdentifier==0x700 && f.sent.back().data.Data[1]==2);
    f.bytes.input("ATFCSMA\r01001\r");f.receive(0x7e8,{2,0x41,0});assert(f.sent.back().identifier.CANIdentifier==0x7e8);
    f.bytes.input("ATFCSM8\r01001\r");f.receive(0x7e8,{2,0x41,0});assert(f.sent.back().identifier.CANIdentifier==0x7e0);
    f.bytes.input("ATCFC0\r09022\r");auto count=f.sent.size();
    f.receive(0x7e8,{0x10,10,0x49,2,1,0x41,0x42,0x43});assert(f.sent.size()==count);
    f.bytes.input("x\r");
    f.bytes.input("ATCAF0\rATH1\rATCRA123\r00112233445566771\r");
    assert(f.sent.back().data.Data[0]==0 && f.sent.back().data.Data[7]==0x77);
    f.receive(0x123,{0xde,0xad,0xbe,0xef});assert(f.bytes.output.find("123 DE AD BE EF\r\r>")!=std::string::npos);
}
void protocolsAndRouting() {
    Fixture f;
    auto http=f.manager.CreateCANService();
    Bytes slcanBytes;CommunicationHandler_SLCAN slcan(slcanBytes,f.manager.CreateCANService(),[](uint32_t,bool){});
    slcanBytes.input("S6\rO\r");slcanBytes.output.clear();
    f.bytes.input("ATSH7E0\r1AC91\r");slcan.poll();assert(slcanBytes.output=="t7E08021AC90000000000\r");
    slcanBytes.input("t7E88065AC90001020300\r");f.elm.poll();assert(f.bytes.output.find("5A C9 00 01 02 03\r\r>")!=std::string::npos);
    CANServiceManager::Frame frame;assert(http->receive(frame) && frame.identifier.CANIdentifier==0x7e0);
    f.bytes.input("ATSP7\rATDPN\r");assert(f.bytes.output=="OK\r\r>7\r\r>");
    f.bytes.input("ATD\rATE0\rATL0\rATSP7\r01001\r");assert(f.baud==500000 && f.sent.back().identifier.CANIdentifier==0x18db33f1);
    f.receive(0x18daf110,{2,0x41,0},1);assert(f.bytes.output.find("41 00\r\r>")!=std::string::npos);
    f.bytes.input("ATSP8\r01001\r");assert(f.baud==250000);f.bytes.input("x\r");
    f.bytes.input("ATPB8101\rATSPB\r01001\r");assert(f.baud==500000);f.bytes.input("x\r");
    f.bytes.input("ATPC\rATIA\r");assert(f.bytes.output=="OK\r\r>N\r\r>");
    f.bytes.input("ATBI\rATIA\r");assert(f.bytes.output=="OK\r\r>Y\r\r>");
    f.bytes.input("ATSP0\rATAT0\rATST01\r01001\r");assert(f.baud==500000);
    f.advance(4);assert(f.baud==250000);f.advance(4);assert(f.baud==500000);f.advance(4);assert(f.baud==250000);
    f.advance(4);assert(f.bytes.output.find("NO DATA\r\r>")!=std::string::npos);
}
int main() { terminal();diagnostics();filtersAndMonitor();multiframe();interleavedAndBoundedResponses();transmitAndFlowModes();protocolsAndRouting();std::cout<<"ELM327 CAN tests passed\n"; }
