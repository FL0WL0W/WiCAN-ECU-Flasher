#include "flash_stream.h"
#include "LZ4.h"
#include <algorithm>
#include <cassert>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <vector>

class MockKernel : public EmbeddedIOServices::ICommunicationService {
public:
    struct Write { size_t offset; std::vector<uint8_t> bytes; };
    int64_t time = 0;
    bool erasing = false, failedErase = false, failedWrite = false, dropAck = false, dropped = false;
    bool downloadDuringErase = false, dataDuringErase = false, dataDuringWrite = false;
    bool compressed = false, exited = false;
    unsigned accepted = 0, busy = 0;
    uint8_t sequence = 1, previous = 0;
    bool previousValid = false;
    size_t offset = 0, maximumTransferMessage = 0;
    std::vector<uint8_t> flash;
    std::deque<Write> writes;
    explicit MockKernel(size_t size) : flash(size, 0) {}
    size_t callbacks() const { return _receiveCallBackMap.size(); }
    void reply(std::initializer_list<uint8_t> bytes) { Receive(bytes.begin(), bytes.size()); }
    void pump(uint32_t ms) {
        time += int64_t(ms) * 1000;
        if (erasing) {
            erasing = false;
            if (failedErase) reply({0x71,1,0xff,1,7,3});
            else { std::fill(flash.begin(), flash.end(), 255); reply({0x71,1,0xff,1,7,2}); }
        } else if (!writes.empty()) {
            auto &w = writes.front(); std::copy(w.bytes.begin(), w.bytes.end(), flash.begin() + w.offset);
            writes.pop_front();
        }
    }
    void Send(const void *data, size_t length) override {
        auto *p = static_cast<const uint8_t *>(data);
        if (p[0] == 0x31) {
            assert(length == 5 && p[1] == 1 && p[2] == 0xff && p[3] == 1 && p[4] == 7);
            erasing = true; reply({0x71,1,0xff,1,7,0});
        } else if (p[0] == 0x34) {
            assert(length == 11); downloadDuringErase = erasing;
            compressed = p[1] == 0x10;
            reply({0x74,0x20,0x0f,0xff});
        } else if (p[0] == 0x36) {
            assert(length >= 3);
            maximumTransferMessage = std::max(maximumTransferMessage, length);
            if (previousValid && p[1] == previous) { reply({0x76,previous}); return; }
            assert(p[1] == sequence);
            if (writes.size() == 2) { ++busy; reply({0x7f,0x36,0x21}); return; }
            std::vector<uint8_t> bytes;
            if (compressed) {
                assert(length >= 4);
                bytes.resize((size_t(p[2]) << 8) | p[3]);
                assert(Kernel::DecodeLZ4Block(p + 4, length - 4, bytes.data(), bytes.size()) == Kernel::LZ4DecodeResult::Success);
            } else bytes.assign(p + 2, p + length);
            assert(offset + bytes.size() <= flash.size());
            dataDuringErase |= erasing; dataDuringWrite |= !writes.empty();
            writes.push_back({offset, bytes}); offset += bytes.size();
            previous = sequence++; previousValid = true; ++accepted;
            if (dropAck && !dropped) { dropped = true; return; }
            reply({0x76,previous}); // ACK queue admission, before pump() programs it.
        } else if (p[0] == 0x37) {
            if (erasing || !writes.empty()) { reply({0x7f,0x37,0x21}); return; }
            if (failedWrite) { reply({0x7f,0x37,0x72}); return; }
            exited = true; reply({0x77});
        } else assert(false);
    }
};
int main() {
    for (bool dropped : {false, true}) {
        const size_t size = dropped ? 16000 : 0x100000;
        MockKernel kernel(size); kernel.dropAck = dropped;
        UDS uds(&kernel, [&](uint32_t ms) { kernel.pump(ms); }, 3, 10);
        std::vector<uint8_t> binary(size);
        for (size_t i = 0; i < size; ++i) binary[i] = (i * 37 + (i >> 8)) & 255;
        size_t readOffset = 0, largestRead = 0;
        auto result = flashStream(uds, kernel, {7,0x20000,uint32_t(size)},
            [&](uint8_t *buffer, size_t count) {
                assert(readOffset + count <= size); largestRead = std::max(largestRead,count);
                std::copy_n(binary.data() + readOffset, count, buffer); readOffset += count;
            }, [&](uint32_t ms) { kernel.pump(ms); }, [&] { return kernel.time; }, [] {});
        assert(result.response.Ok() && result.bytes == size && result.stage == "complete");
        assert(kernel.flash == binary && kernel.exited && kernel.writes.empty());
        assert(kernel.downloadDuringErase && kernel.dataDuringWrite);
        if (!dropped) assert(kernel.dataDuringErase && result.transfers > 256 && kernel.busy > 0);
        assert(result.compressed && result.eraseCompleted && result.retries > 0);
        assert(largestRead <= 4000 && readOffset == size && kernel.callbacks() == 0);
        assert(result.transfers == kernel.accepted); // No duplicate write after lost ACK.
    }
    {
        const size_t size = 16384;
        MockKernel kernel(size);
        UDS uds(&kernel, [&](uint32_t ms) { kernel.pump(ms); }, 3, 10);
        std::vector<uint8_t> binary(size);
        uint32_t random = 123456789;
        for (auto &byte : binary) {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            byte = static_cast<uint8_t>(random);
        }
        size_t offset = 0;
        auto result = flashStream(uds, kernel, {7,0x20000,uint32_t(size),440},
            [&](uint8_t *buffer, size_t count) {
                std::copy_n(binary.data() + offset, count, buffer);
                offset += count;
            }, [&](uint32_t ms) { kernel.pump(ms); }, [&] { return kernel.time; }, [] {});
        assert(result.response.Ok() && result.compressed && result.bytes == size);
        assert(kernel.flash == binary && kernel.exited);
        assert(kernel.maximumTransferMessage <= 440);
        assert(kernel.maximumTransferMessage > 400);
    }
    {
        MockKernel kernel(16000); kernel.failedErase = true;
        UDS uds(&kernel, [&](uint32_t ms) { kernel.pump(ms); }, 3, 10);
        auto result = flashStream(uds, kernel, {7,0x20000,16000},
            [](uint8_t *p, size_t n) { std::fill_n(p,n,0x55); },
            [&](uint32_t ms) { kernel.pump(ms); }, [&] { return kernel.time; }, [] {});
        assert(result.response.status == UDSStatus::NegativeResponse && result.response.negativeResponseCode == 0x72);
        assert(!kernel.exited && kernel.callbacks() == 0);
    }
    {
        MockKernel kernel(16000); kernel.failedWrite = true;
        UDS uds(&kernel, [&](uint32_t ms) { kernel.pump(ms); }, 3, 10);
        auto result = flashStream(uds,kernel,{7,0x20000,16000},
            [](uint8_t *p,size_t n) { std::fill_n(p,n,0x55); },
            [&](uint32_t ms) { kernel.pump(ms); }, [&] { return kernel.time; }, [] {});
        assert(result.bytes==16000 && result.stage=="finish writes");
        assert(result.response.status==UDSStatus::NegativeResponse && result.response.negativeResponseCode==0x72);
        assert(!kernel.exited && kernel.callbacks()==0);
    }
    {
        MockKernel kernel(16000);
        UDS uds(&kernel, [&](uint32_t ms) { kernel.pump(ms); }, 3, 10);
        bool failed = false;
        try {
            flashStream(uds,kernel,{7,0x20000,16000},
                [](uint8_t *,size_t) { throw std::runtime_error("truncated HTTP upload"); },
                [&](uint32_t ms) { kernel.pump(ms); }, [&] { return kernel.time; }, [] {});
        } catch (const std::runtime_error &) { failed = true; }
        assert(failed && !kernel.accepted && !kernel.exited && kernel.callbacks() == 0);
    }
    {
        MockKernel kernel(16000);
        UDS uds(&kernel,[&](uint32_t ms){kernel.pump(ms);},3,10);
        unsigned checks=0;
        const auto result=flashStream(uds,kernel,{7,0x20000,16000},
            [](uint8_t *p,size_t n){std::fill_n(p,n,0x55);},
            [&](uint32_t ms){kernel.pump(ms);},[&]{return kernel.time;},[&]{
                if(++checks==3)throw std::runtime_error("CAN TX queue stalled");
            });
        assert(!result.response.Ok() && result.transportError=="CAN TX queue stalled");
        assert(result.stage=="transfer data" && result.bytes==0 && result.retries==0);
        assert(kernel.accepted==1 && !kernel.exited && kernel.callbacks()==0);
    }
    {
        MockKernel kernel(16000);
        UDS uds(&kernel, [&](uint32_t ms) { kernel.pump(ms); }, 3, 10);
        unsigned checks = 0, recovered = 0;
        auto result = flashStream(uds, kernel, {7, 0x20000, 16000},
            [](uint8_t *p, size_t n) { std::fill_n(p, n, 0x55); },
            [&](uint32_t ms) { kernel.pump(ms); }, [&] { return kernel.time; },
            [&] {
                if (++checks == 2) throw std::runtime_error("ISO-TP flow control timeout");
            },
            [&] { ++recovered; return true; });
        assert(result.response.Ok() && result.bytes == 16000 && recovered == 1);
        assert(result.retries >= 1 && result.eraseCompleted);
        assert(kernel.exited && kernel.callbacks() == 0);
    }
    std::cout << "Binary stream: erase/write overlap, bounded reads, LZ4, backpressure, retry, rollover and completion checks passed\n";
}
