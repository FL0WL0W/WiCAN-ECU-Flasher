#include "websocket_server.h"
#include "queued_communication_service.h"
#include "slcan_handler.h"
#include "can_transport.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#include <deque>
#include <memory>
#include <vector>
#include <cstdlib>
#include <cstring>
#include <cerrno>

namespace {
struct Session {
    httpd_handle_t server;
    int fd;
    bool isotp;
    uint32_t baud,rx,tx;
    bool extended,initialized=false;
    std::atomic<bool> closed{false},scheduled{false};
    QueuedCommunicationService bytes;
    std::unique_ptr<CommunicationHandler_SLCAN> slcan;
    std::unique_ptr<CANTransport> iso;
    std::string fragment;
    httpd_ws_type_t fragmentType=HTTPD_WS_TYPE_CONTINUE;
    Session(httpd_handle_t server,int fd,bool isotp,uint32_t baud,uint32_t rx,uint32_t tx,bool extended)
        :server(server),fd(fd),isotp(isotp),baud(baud),rx(rx),tx(tx),extended(extended) {
        bytes.reset(true);
        auto &bus=can_bus();
        if(isotp) {
            iso=std::make_unique<CANTransport>(bus,rx,tx,extended);
            iso->RegisterReceiveCallBack([this](auto *,const void *data,size_t length) {
                bytes.Send(data,length);return length;
            });
            bytes.RegisterReceiveCallBack([this](auto *,const void *data,size_t length) {
                iso->Send(data,length);return length;
            });
        } else slcan=std::make_unique<CommunicationHandler_SLCAN>(bytes,bus.manager.CreateCANService(),
            [&bus](uint32_t rate,bool listen){bus.select(rate,listen);});
    }
};
std::mutex sessionsMutex;
std::vector<std::shared_ptr<Session>> sessions;
void freeSession(void *context) {
    auto *session=static_cast<Session *>(context);
    session->closed=true;session->bytes.reset(false);
    std::lock_guard<std::mutex> lock(sessionsMutex);
    sessions.erase(std::remove_if(sessions.begin(),sessions.end(),[session](const auto &p){return p.get()==session;}),sessions.end());
}
void sendOutput(void *argument) {
    std::unique_ptr<std::shared_ptr<Session>> owner(static_cast<std::shared_ptr<Session> *>(argument));
    auto &session=**owner;
    if(!session.closed) {
        auto output=session.bytes.output(4095,!session.isotp);
        if(!output.empty()) {
            httpd_ws_frame_t frame{};frame.final=true;
            frame.type=session.isotp?HTTPD_WS_TYPE_BINARY:HTTPD_WS_TYPE_TEXT;
            frame.payload=reinterpret_cast<uint8_t *>(output.data());frame.len=output.size();
            if(httpd_ws_send_frame_async(session.server,session.fd,&frame)!=ESP_OK) {
                session.closed=true;shutdown(session.fd,SHUT_RDWR);
            } else httpd_sess_update_lru_counter(session.server,session.fd);
        }
    }
    session.scheduled=false;
}
void closeSession(void *argument) {
    std::unique_ptr<std::shared_ptr<Session>> owner(static_cast<std::shared_ptr<Session> *>(argument));
    auto &session=**owner;
    // The peer may have disconnected while a CAN send was waiting. Check
    // identity on the HTTP task before touching a potentially reused descriptor.
    if(httpd_sess_get_ctx(session.server,session.fd)==&session)shutdown(session.fd,SHUT_RDWR);
}
void requestClose(const std::shared_ptr<Session> &session) {
    if(session->closed.exchange(true))return;
    auto *owner=new std::shared_ptr<Session>(session);
    if(httpd_queue_work(session->server,closeSession,owner)!=ESP_OK)delete owner;
}
void schedule(const std::shared_ptr<Session> &session) {
    if(session->closed || !session->bytes.hasOutput() || session->scheduled.exchange(true))return;
    auto *owner=new std::shared_ptr<Session>(session);
    if(httpd_queue_work(session->server,sendOutput,owner)!=ESP_OK) {
        delete owner;session->scheduled=false;
    }
}
uint32_t parameter(const std::string &query,const char *key,uint32_t fallback) {
    char text[40];
    auto err=httpd_query_key_value(query.c_str(),key,text,sizeof(text));
    if(err==ESP_ERR_NOT_FOUND)return fallback;
    if(err!=ESP_OK || !text[0] || text[0]=='-' || text[0]=='+')throw std::invalid_argument("invalid bridge parameter");
    char *end=nullptr;errno=0;
    auto number=strtoul(text,&end,0);
    if(errno || *end || number>UINT32_MAX)throw std::invalid_argument("invalid bridge parameter");
    return number;
}
void sessionWorker(void *argument);
esp_err_t beforeHandshake(httpd_req_t *req) {
    try {
        bool iso=std::string(req->uri).rfind("/ws/isotp",0)==0;
        uint32_t baud=500000,rx=0x7e8,tx=0x7e0;bool extended=false;
        if(iso) {
            size_t length=httpd_req_get_url_query_len(req);
            if(length>256)throw std::invalid_argument("bridge parameters exceed 256 bytes");
            std::string query(length+1,'\0');
            if(length && httpd_req_get_url_query_str(req,query.data(),query.size())!=ESP_OK)
                throw std::invalid_argument("invalid bridge parameters");
            baud=parameter(query,"baudRate",baud);rx=parameter(query,"rxId",rx);tx=parameter(query,"txId",tx);
            char value[8];auto err=httpd_query_key_value(query.c_str(),"extended",value,sizeof(value));
            if(err!=ESP_ERR_NOT_FOUND) {
                if(err!=ESP_OK || (strcmp(value,"true") && strcmp(value,"false")))throw std::invalid_argument("extended must be true or false");
                extended=!strcmp(value,"true");
            }
            if(!CANBus::supported(baud) || rx>(extended?0x1fffffffU:0x7ffU) || tx>(extended?0x1fffffffU:0x7ffU))
                throw std::invalid_argument("unsupported bitrate or CAN identifier");
        }
        std::lock_guard<std::mutex> lock(sessionsMutex);
        if(sessions.size()>=4) {
            httpd_resp_set_status(req,"503 Service Unavailable");httpd_resp_sendstr(req,"WebSocket session limit reached");return ESP_FAIL;
        }
        int socket=httpd_req_to_sockfd(req);
        // WebSocket sends execute on HTTPD's task; a slow reader must not
        // hold up every HTTP/WebSocket connection for the default ten seconds.
        timeval timeout{0,100000};
        if(setsockopt(socket,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout))!=0)
            throw std::runtime_error("cannot set bridge send timeout");
        auto session=std::make_shared<Session>(req->handle,socket,iso,baud,rx,tx,extended);
        sessions.push_back(session);req->sess_ctx=session.get();req->free_ctx=freeSession;
        auto *owner=new std::shared_ptr<Session>(session);
        if(xTaskCreate(sessionWorker,"ws-bridge",6144,owner,4,nullptr)!=pdPASS) {
            delete owner;session->closed=true;throw std::runtime_error("cannot start bridge task");
        }
        return ESP_OK;
    } catch(const std::exception &e) {
        httpd_resp_set_status(req,"400 Bad Request");httpd_resp_sendstr(req,e.what());return ESP_FAIL;
    }
}
esp_err_t handler(httpd_req_t *req) {
    if(req->method==HTTP_GET) {
        if(req->sess_ctx)return ESP_OK;
        httpd_resp_set_status(req,"400 Bad Request");return httpd_resp_sendstr(req,"WebSocket upgrade required");
    }
    auto *session=static_cast<Session *>(req->sess_ctx);
    if(!session || session->closed)return ESP_FAIL;
    httpd_ws_frame_t frame{};
    if(httpd_ws_recv_frame(req,&frame,0)!=ESP_OK)return ESP_FAIL;
    if(frame.len>4095)return ESP_FAIL;
    std::string message(frame.len,'\0');frame.payload=reinterpret_cast<uint8_t *>(message.data());
    if(frame.len && httpd_ws_recv_frame(req,&frame,message.size())!=ESP_OK)return ESP_FAIL;
    if(frame.type==HTTPD_WS_TYPE_CLOSE)return ESP_FAIL;
    auto expected=session->isotp?HTTPD_WS_TYPE_BINARY:HTTPD_WS_TYPE_TEXT;
    if(frame.type==HTTPD_WS_TYPE_CONTINUE) {
        if(session->fragmentType!=expected)return ESP_FAIL;
    } else {
        if(frame.type!=expected || session->fragmentType!=HTTPD_WS_TYPE_CONTINUE)return ESP_FAIL;
        session->fragmentType=frame.type;
    }
    if(session->fragment.size()+message.size()>4095)return ESP_FAIL;
    session->fragment+=message;
    if(frame.final) {
        if(session->isotp && session->fragment.empty())return ESP_FAIL;
        session->bytes.input(session->fragment.data(),session->fragment.size());
        session->fragment.clear();session->fragmentType=HTTPD_WS_TYPE_CONTINUE;
    }
    return session->bytes.failed()?ESP_FAIL:ESP_OK;
}
void sessionWorker(void *argument) {
    {
        std::unique_ptr<std::shared_ptr<Session>> owner(static_cast<std::shared_ptr<Session> *>(argument));
        auto session=*owner;
        while(!session->closed) {
            try {
                if(!session->initialized) {
                    if(session->isotp){can_bus().select(session->baud);session->iso->clearFrames();}
                    session->initialized=true;
                }
                session->bytes.dispatch();
                if(session->isotp) {
                    session->iso->delay(0);
                    if(!session->iso->failure.empty())throw std::runtime_error(session->iso->failure);
                } else session->slcan->poll();
                if(session->bytes.failed())throw std::runtime_error("WebSocket queue overflow");
                schedule(session);
            } catch(const std::exception &e) {
                ESP_LOGW("websocket","Closing bridge: %s",e.what());
                requestClose(session);
            }
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    vTaskDelete(nullptr);
}
}
void register_websockets(httpd_handle_t server) {
    for(const char *path:{"/ws/slcan","/ws/isotp"}) {
        httpd_uri_t uri{};uri.uri=path;uri.method=HTTP_GET;uri.handler=handler;
        uri.is_websocket=true;uri.ws_pre_handshake_cb=beforeHandshake;
        ESP_ERROR_CHECK(httpd_register_uri_handler(server,&uri));
    }
}
