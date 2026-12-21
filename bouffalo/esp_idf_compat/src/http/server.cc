// Synchronous, bounded subset of esp_http_server, for the AP interface only.
#include "esp_http_server.h"
#include <freertos/task.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <strings.h>
#include <algorithm>
#include "captive_dns.h"
#undef bind
#undef recvfrom
#include <esp_wifi.h>

struct bl_http_server {
    int listener;
    httpd_config_t cfg;
    httpd_uri_t handlers[24];
    std::atomic<unsigned> count;
    std::atomic<bool> stop, running;
};
namespace {
bl_http_server server;
constexpr size_t limit=4096;
constexpr size_t max_body=8192;
struct Request {
    int fd;
    char head[limit+1],body[max_body+1];
    char* headers;
    size_t pos;
    bool sent;
    char status[48],type[96],extra[512];
};
Request current __attribute__((section(".psram_noinit.http"),aligned(16)));
Request& context(httpd_req_t* req){return *static_cast<Request*>(req->priv);}
esp_err_t copyText(char* dest,size_t size,const char* s,size_t len){
    if(!dest||len>=size)return ESP_ERR_INVALID_SIZE;
    memcpy(dest,s,len);dest[len]=0;return ESP_OK;
}
bool writeAll(int fd,const char* ptr,size_t len){
    while(len && !server.stop){
        int n=lwip_send(fd,ptr,std::min<size_t>(len,4096),0);
        if(n<=0)return false;
        ptr+=n;len-=n;
    }
    return !len;
}
bool header(Request& r,ssize_t size){
    if(r.sent)return true;
    char buf[800], length[48]="Transfer-Encoding: chunked\r\n";
    if(size>=0)snprintf(length,sizeof(length),"Content-Length: %u\r\n",(unsigned)size);
    int n=snprintf(buf,sizeof(buf),"HTTP/1.1 %s\r\nContent-Type: %s\r\nConnection: close\r\n%s%s\r\n",
        *r.status?r.status:"200 OK", *r.type?r.type:"text/html; charset=utf-8",length,r.extra);
    r.sent=true;
    return n>0&&(size_t)n<sizeof(buf)&&writeAll(r.fd,buf,n);
}
const char* value(const char* line,const char* key){
    size_t n=strlen(key);
    if(strncasecmp(line,key,n) || line[n]!=':')return nullptr;
    line+=n+1;
    while(*line==' '||*line=='\t')++line;
    return line;
}
void serve(Request& r){
    size_t used=0;
    char* end=nullptr;
    TickType_t start=xTaskGetTickCount();
    while(!end){
        if(server.stop||used==limit||xTaskGetTickCount()-start>pdMS_TO_TICKS(15000))return;
        int n=lwip_recv(r.fd,r.head+used,limit-used,0);
        if(n<=0||(!used && !r.head[0])) return;
        used+=n;r.head[used]=0;
        end=strstr(r.head,"\r\n\r\n");
    }
    size_t parsed=end+4-r.head;
    *end=0;
    char* method=r.head;
    char* line=strstr(method,"\r\n");
    if(!line)return;
    *line=0;
    char* path=strchr(method,' ');
    if(!path)return;
    *path++=0;
    char *version=strchr(path,' ');
    if(!version||*path!='/'||version-path>1024)return;
    *version=0;
    r.headers=line+2;
    size_t size=0;
    bool seen=false;
    for(char* h=r.headers;h<=end && *h;h+=strlen(h)+1){
        char* next=strstr(h,"\r\n");
        if(next){*next=0;memmove(next+1,next+2,strlen(next+2)+1);}
        if(value(h,"Transfer-Encoding"))return;
        if(const char* v=value(h,"Content-Length")){
            if(seen||!*v)return;
            seen=true;
            while(*v){
                if(*v<'0'||*v>'9')return;
                size=size*10+(*v++-'0');
                if(size>max_body)return;
            }
        }
        if(!next){h[strlen(h)+1]=0;break;}
    }
    httpd_req_t req={path,size,nullptr,&r};
    if(strcmp(method,"GET")&&strcmp(method,"POST")){httpd_resp_send_err(&req,HTTPD_400_BAD_REQUEST,"Method");return;}
    auto op=method[0]=='G'?HTTP_GET:HTTP_POST;
    size_t have=std::min(size,used-parsed);
    memcpy(r.body,r.head+parsed,have);
    while(have<size){
        if(server.stop||xTaskGetTickCount()-start>pdMS_TO_TICKS(15000))return;
        int n=lwip_recv(r.fd,r.body+have,size-have,0);
        if(n<=0)return;
        have+=n;
    }
    size_t pathlen=strcspn(path,"?");
    for(unsigned i=0;i<server.count;i++){
        auto& h=server.handlers[i];
        if(h.method==op&&(server.cfg.uri_match_fn?server.cfg.uri_match_fn(h.uri,path,pathlen):
           (strlen(h.uri)==pathlen&&!strncmp(h.uri,path,pathlen)))){
            req.user_ctx=h.user_ctx;
            h.handler(&req);
            return;
        }
    }
    httpd_resp_send_err(&req,HTTPD_404_NOT_FOUND,"Not found");
}
void worker(void*){
    int fd=server.listener;
    while(!server.stop){
        fd_set pending;FD_ZERO(&pending);FD_SET(fd,&pending);
        timeval t={0,100000};
        if(lwip_select(fd+1,&pending,nullptr,nullptr,&t)<=0)continue;
        int client=lwip_accept(fd,nullptr,nullptr);
        if(client<0)continue;
        timeval timeout={2,0};
        lwip_setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
        timeout.tv_sec=server.cfg.send_wait_timeout;
        lwip_setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
        memset(&current,0,sizeof(current));
        current.fd=client;
        serve(current);
        memset(&current,0,sizeof(current));
        lwip_close(client);
    }
    lwip_close(fd);
    server.running=false;
    vTaskDelete(nullptr);
}
}
esp_err_t httpd_start(httpd_handle_t* out,const httpd_config_t* cfg){
    if(!out||!cfg||cfg->max_uri_handlers>24||server.running)return ESP_ERR_INVALID_ARG;
    int fd=lwip_socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if(fd<0)return ESP_FAIL;
    sockaddr_in addr={};addr.sin_family=AF_INET;addr.sin_port=htons(cfg->server_port);
    int yes=1;
    lwip_setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));
    if(bl_portal_bind(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))<0||lwip_listen(fd,4)<0){
        lwip_close(fd);return ESP_FAIL;
    }
    server.listener=fd;server.cfg=*cfg;server.stop=false;server.count=0;server.running=true;
    if(xTaskCreate(worker,"httpd",16384,nullptr,5,nullptr)!=pdPASS){
        lwip_close(fd);server.running=false;return ESP_ERR_NO_MEM;
    }
    *out=&server;
    return ESP_OK;
}
esp_err_t httpd_stop(httpd_handle_t s){
    if(s!=&server)return ESP_ERR_INVALID_ARG;
    s->stop=true;
    while(s->running)vTaskDelay(pdMS_TO_TICKS(20));
    return ESP_OK;
}
esp_err_t httpd_register_uri_handler(httpd_handle_t s,const httpd_uri_t *h){
    if(!s||!h||!h->uri||!h->handler||s->count>=s->cfg.max_uri_handlers)return ESP_ERR_INVALID_ARG;
    s->handlers[s->count]=*h;
    ++s->count;
    return ESP_OK;
}
bool httpd_uri_match_wildcard(const char* pattern,const char* path,size_t n){
    size_t len=strlen(pattern);
    if(len&&pattern[len-1]=='*')return n>=len-1&&!strncmp(pattern,path,len-1);
    return n==len&&!strncmp(pattern,path,n);
}
esp_err_t httpd_query_key_value(const char* q,const char* key,char* buf,size_t size){
    size_t k=strlen(key);
    while(q&&*q){
        size_t len=strcspn(q,"&");
        if(len>k&&!memcmp(q,key,k)&&q[k]=='=')return copyText(buf,size,q+k+1,len-k-1);
        q=q[len]?q+len+1:nullptr;
    }
    return ESP_ERR_NOT_FOUND;
}
esp_err_t httpd_req_get_url_query_str(httpd_req_t* req,char* buf,size_t size){
    auto p=strchr(req->uri,'?');
    return p?copyText(buf,size,p+1,strlen(p+1)):ESP_ERR_NOT_FOUND;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t* req,const char* key,char* buf,size_t size){
    for(auto p=context(req).headers;*p;p+=strlen(p)+1)
        if(auto v=value(p,key))return copyText(buf,size,v,strlen(v));
    return ESP_ERR_NOT_FOUND;
}
int httpd_req_recv(httpd_req_t* req,char* buf,size_t size){
    auto& r=context(req);
    size=std::min(size,req->content_len-r.pos);
    memcpy(buf,r.body+r.pos,size);r.pos+=size;return size;
}
esp_err_t httpd_resp_set_hdr(httpd_req_t* req,const char* key,const char* v){
    if(!strcasecmp(key,"Connection"))return ESP_OK;
    if(strpbrk(v,"\r\n")||strpbrk(key,"\r\n"))return ESP_ERR_INVALID_ARG;
    auto& r=context(req);
    size_t len=strlen(r.extra),left=sizeof(r.extra)-len;
    int n=snprintf(r.extra+len,left,"%s: %s\r\n",key,v);
    return n>=0&&(size_t)n<left?ESP_OK:ESP_FAIL;
}
esp_err_t httpd_resp_set_type(httpd_req_t* req,const char* s){
    auto& r=context(req);return copyText(r.type,sizeof(r.type),s,strlen(s));
}
esp_err_t httpd_resp_set_status(httpd_req_t* req,const char* s){
    auto& r=context(req);return copyText(r.status,sizeof(r.status),s,strlen(s));
}
esp_err_t httpd_resp_send(httpd_req_t* req,const char* s,ssize_t len){
    if(len==HTTPD_RESP_USE_STRLEN)len=s?strlen(s):0;
    auto& r=context(req);
    return len>=0&&header(r,len)&&writeAll(r.fd,s,len)?ESP_OK:ESP_FAIL;
}
esp_err_t httpd_resp_sendstr(httpd_req_t* req,const char* s){return httpd_resp_send(req,s,-1);}
esp_err_t httpd_resp_sendstr_chunk(httpd_req_t* req,const char* s){
    auto& r=context(req);
    size_t len=s?strlen(s):0;
    char buf[24];int n=snprintf(buf,sizeof(buf),"%x\r\n",(unsigned)len);
    return header(r,-1)&&writeAll(r.fd,buf,n)&&writeAll(r.fd,s,len)&&writeAll(r.fd,"\r\n",2)?ESP_OK:ESP_FAIL;
}
esp_err_t httpd_resp_send_err(httpd_req_t* req,httpd_err_code_t e,const char* msg){
    httpd_resp_set_status(req,e==HTTPD_400_BAD_REQUEST?"400 Bad Request":e==HTTPD_404_NOT_FOUND?"404 Not Found":"500 Internal Server Error");
    httpd_resp_set_type(req,"text/plain");
    return httpd_resp_sendstr(req,msg);
}
esp_err_t httpd_resp_send_408(httpd_req_t* req){
    httpd_resp_set_status(req,"408 Request Timeout");return httpd_resp_send(req,nullptr,0);
}
