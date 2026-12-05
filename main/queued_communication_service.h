#pragma once
#include "ICommunicationService.h"
#include <deque>
#include <mutex>
#include <string>
#include <algorithm>

// Bounded handoff between network/BLE callbacks and a protocol's owning task.
class QueuedCommunicationService : public EmbeddedIOServices::ICommunicationService {
public:
    void Send(const void *data, size_t length) override { push(output_, outputBytes_, data, length); }
    bool Ready() override { std::lock_guard<std::mutex> lock(mutex_); return connected_ && !failed_; }
    bool hasOutput() { std::lock_guard<std::mutex> lock(mutex_); return !output_.empty(); }
    bool failed() { std::lock_guard<std::mutex> lock(mutex_); return failed_; }
    void reset(bool connected) {
        std::lock_guard<std::mutex> lock(mutex_);
        input_.clear();output_.clear();inputBytes_=outputBytes_=0;failed_=false;connected_=connected;
    }
    void input(const void *data,size_t length) { push(input_,inputBytes_,data,length); }
    void dispatch() {
        for(unsigned i=0;i<32;++i) {
            std::string bytes;
            { std::lock_guard<std::mutex> lock(mutex_);
              if(input_.empty() || failed_ || !connected_) return;
              bytes=std::move(input_.front());input_.pop_front();inputBytes_-=bytes.size(); }
            Receive(bytes.data(),bytes.size());
        }
    }
    std::string output(size_t maximum,bool merge=false) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string bytes;
        while(!output_.empty() && bytes.size()<maximum) {
            auto &next=output_.front();size_t length=std::min(maximum-bytes.size(),next.size());
            bytes.append(next,0,length);next.erase(0,length);outputBytes_-=length;
            if(next.empty())output_.pop_front();
            if(!merge)break;
        }
        return bytes;
    }
    void retry(const std::string &bytes) {
        std::lock_guard<std::mutex> lock(mutex_);
        if(bytes.size()>capacity-outputBytes_) { failed_=true;return; }
        output_.push_front(bytes);outputBytes_+=bytes.size();
    }
private:
    void push(std::deque<std::string> &queue,size_t &count,const void *data,size_t length) {
        std::lock_guard<std::mutex> lock(mutex_);
        if(!connected_ || failed_ || !length)return;
        if(length>capacity-count || queue.size()>=256) { failed_=true;return; }
        queue.emplace_back(static_cast<const char *>(data),length);count+=length;
    }
    static constexpr size_t capacity=16384;
    std::mutex mutex_;
    std::deque<std::string> input_,output_;
    size_t inputBytes_=0,outputBytes_=0;
    bool connected_=false,failed_=false;
};
