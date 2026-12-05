#include "device_api.h"
#include "http_dispatch.h"
#include "network.h"
#include "storage_path.h"
#include "esp_system.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
namespace {
using JSON = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
struct Error : std::runtime_error {
    const char *status;
    Error(const char *status, const char *message) : std::runtime_error(message), status(status) {}
};
esp_err_t reply(httpd_req_t *req, cJSON *json, const char *status = "200 OK") {
    std::unique_ptr<char, decltype(&cJSON_free)> text(cJSON_PrintUnformatted(json), cJSON_free);
    if (!text) return ESP_FAIL;
    httpd_resp_set_status(req, status); httpd_resp_set_type(req,"application/json");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_sendstr(req,text.get());
}
JSON body(httpd_req_t *req) {
    if (req->content_len > 2048) throw Error("413 Payload Too Large","Wi-Fi configuration exceeds 2048 bytes");
    std::string text(req->content_len,'\0'); size_t offset=0;
    while (offset<text.size()) {
        int n=httpd_req_recv(req,text.data()+offset,text.size()-offset);
        if(n==HTTPD_SOCK_ERR_TIMEOUT) throw Error("408 Request Timeout","body timed out");
        if(n<=0) throw std::invalid_argument("incomplete body");
        offset+=n;
    }
    JSON json(cJSON_ParseWithLengthOpts(text.c_str(),text.size()+1,nullptr,true),cJSON_Delete);
    if(!json || !cJSON_IsObject(json.get())) throw std::invalid_argument("expected a JSON object");
    return json;
}
esp_err_t handle(httpd_req_t *req) {
    const auto &site=request_site(req);
    const std::string prefix=std::string(site.folder)+"/";
    std::string path(req->uri); path=path.substr(0,path.find('?'));
    if(path=="/api/wifi") {
        if(req->method==HTTP_GET) { JSON json(network_status(),cJSON_Delete); return reply(req,json.get()); }
        auto json=body(req); save_network(json.get());
        JSON out(cJSON_CreateObject(),cJSON_Delete);
        cJSON_AddBoolToObject(out.get(),"ok",true);cJSON_AddBoolToObject(out.get(),"restartRequired",true);
        return reply(req,out.get());
    }
    if(path=="/api/restart") {
        auto result=httpd_resp_sendstr(req,"{\"ok\":true}");
        if(xTaskCreate([](void *) { vTaskDelay(pdMS_TO_TICKS(300));esp_restart(); },"restart",2048,nullptr,3,nullptr)!=pdPASS)
            return ESP_FAIL;
        return result;
    }
    if(path=="/api/files") {
        JSON out(cJSON_CreateObject(),cJSON_Delete);auto *files=cJSON_AddArrayToObject(out.get(),"files");
        DIR *directory=opendir("/mm"); if(!directory) throw Error("500 Internal Server Error","cannot list files");
        while(auto *entry=readdir(directory)) {
            std::string storedName(entry->d_name);
            if(storedName.rfind(prefix,0)!=0)continue;
            auto relative=storedName.substr(prefix.size());
            if(relative.empty() || relative.rfind(".upload-",0)==0)continue;
            auto name=std::string("/mm/")+storedName; struct stat state{};
            if(stat(name.c_str(),&state)!=0) continue;
            auto *file=cJSON_CreateObject();cJSON_AddStringToObject(file,"path",relative.c_str());
            cJSON_AddNumberToObject(file,"size",state.st_size);cJSON_AddItemToArray(files,file);
        }
        closedir(directory); return reply(req,out.get());
    }
    if(path.rfind("/upload/",0)==0) {
        auto relative=path.substr(7);
        if(relative.empty() || relative.back()=='/' || relative=="/" || relative.rfind("/.upload-",0)==0)
            throw std::invalid_argument("a file path is required");
        auto destination=storage_path(relative,site.folder);
        if(destination.rfind("/mm/"+prefix+".upload-",0)==0)throw std::invalid_argument("reserved upload path");
        if(req->content_len==0) throw std::invalid_argument("empty uploads are not supported");
        if(req->content_len>0x100000) throw Error("413 Payload Too Large","file exceeds 1 MiB");
        char temporary[64];snprintf(temporary,sizeof(temporary),"/mm/%s/.upload-%08lx",site.folder,(unsigned long)esp_random());
        FILE *file=fopen(temporary,"wb");if(!file) throw Error("507 Insufficient Storage","cannot create upload");
        try {
            char buffer[4096];size_t remaining=req->content_len;
            while(remaining) {
                int count=httpd_req_recv(req,buffer,std::min(remaining,sizeof(buffer)));
                if(count==HTTPD_SOCK_ERR_TIMEOUT) throw Error("408 Request Timeout","upload timed out");
                if(count<=0) throw std::invalid_argument("incomplete upload");
                if(fwrite(buffer,1,count,file)!=size_t(count)) throw Error("507 Insufficient Storage","cannot write file");
                remaining-=count;vTaskDelay(1);
            }
            int result=fclose(file);file=nullptr;
            if(result!=0 || rename(temporary,destination.c_str())!=0)
                throw Error("507 Insufficient Storage","cannot commit file");
        } catch(...) { if(file)fclose(file);unlink(temporary);throw; }
        JSON out(cJSON_CreateObject(),cJSON_Delete);cJSON_AddBoolToObject(out.get(),"ok",true);
        cJSON_AddNumberToObject(out.get(),"bytes",req->content_len);return reply(req,out.get());
    }
    throw Error("404 Not Found","unknown endpoint");
}
esp_err_t handler(httpd_req_t *req) {
    try{return handle(req);}
    catch(const std::exception &e) {
        auto *error=dynamic_cast<const Error *>(&e);
        JSON out(cJSON_CreateObject(),cJSON_Delete);cJSON_AddBoolToObject(out.get(),"ok",false);
        cJSON_AddStringToObject(out.get(),"error",e.what());
        httpd_resp_set_hdr(req,"Connection","close");
        reply(req,out.get(),error?error->status:dynamic_cast<const std::invalid_argument *>(&e)?"400 Bad Request":"500 Internal Server Error");
        return ESP_FAIL;
    }
}
}
void register_device_api(httpd_handle_t server, const WebSite &site) {
    for(auto route:{std::pair{"/api/wifi",HTTP_GET},std::pair{"/api/wifi",HTTP_POST},
                    std::pair{"/api/restart",HTTP_POST},std::pair{"/api/files",HTTP_GET},std::pair{"/upload/*",HTTP_POST}}) {
        httpd_uri_t uri{};uri.uri=route.first;uri.method=route.second;uri.handler=[](httpd_req_t *req){return dispatch_http(req,handler);};
        uri.user_ctx=const_cast<WebSite *>(&site);
        ESP_ERROR_CHECK(httpd_register_uri_handler(server,&uri));
    }
}
