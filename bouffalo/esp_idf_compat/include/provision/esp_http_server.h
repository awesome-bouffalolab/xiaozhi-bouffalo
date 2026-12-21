#pragma once
#include <esp_err.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct bl_http_server *httpd_handle_t;
typedef bool (*httpd_uri_match_func_t)(const char *,const char *,size_t);
typedef struct {uint16_t server_port,max_uri_handlers;httpd_uri_match_func_t uri_match_fn;unsigned recv_wait_timeout,send_wait_timeout;} httpd_config_t;
#define HTTPD_DEFAULT_CONFIG() {80,8,NULL,5,5}
typedef enum {HTTP_GET,HTTP_POST} httpd_method_t;
typedef struct {const char *uri; size_t content_len; void *user_ctx;void *priv;} httpd_req_t;
typedef struct { const char* uri; httpd_method_t method; esp_err_t (*handler)(httpd_req_t*); void *user_ctx; } httpd_uri_t;
#define HTTPD_RESP_USE_STRLEN (-1)
#define HTTPD_SOCK_ERR_TIMEOUT (-3)
typedef enum {HTTPD_400_BAD_REQUEST=400,HTTPD_404_NOT_FOUND=404,HTTPD_500_INTERNAL_SERVER_ERROR=500} httpd_err_code_t;
esp_err_t httpd_start(httpd_handle_t*,const httpd_config_t*);
esp_err_t httpd_stop(httpd_handle_t);
esp_err_t httpd_register_uri_handler(httpd_handle_t,const httpd_uri_t*);
bool httpd_uri_match_wildcard(const char*,const char*,size_t);
esp_err_t httpd_query_key_value(const char*,const char*,char*,size_t);
esp_err_t httpd_req_get_url_query_str(httpd_req_t*,char*,size_t);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t*,const char*,char*,size_t);
int httpd_req_recv(httpd_req_t*,char*,size_t);
esp_err_t httpd_resp_set_hdr(httpd_req_t*,const char*,const char*);
esp_err_t httpd_resp_set_type(httpd_req_t*,const char*);
esp_err_t httpd_resp_set_status(httpd_req_t*,const char*);
esp_err_t httpd_resp_send(httpd_req_t*,const char*,ssize_t);
esp_err_t httpd_resp_sendstr(httpd_req_t*,const char*);
esp_err_t httpd_resp_sendstr_chunk(httpd_req_t*,const char*);
esp_err_t httpd_resp_send_err(httpd_req_t*,httpd_err_code_t,const char*);
esp_err_t httpd_resp_send_408(httpd_req_t*);
#ifdef __cplusplus
}
#endif
