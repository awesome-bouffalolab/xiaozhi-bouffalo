#pragma once
#include <lwip/sockets.h>
#ifdef __cplusplus
extern "C" {
#endif
int bl_portal_bind(int,const struct sockaddr*,socklen_t);
ssize_t bl_dns_question(int,void*,size_t,int,struct sockaddr*,socklen_t*);
#ifdef __cplusplus
}
#undef bind
#undef recvfrom
#define bind bl_portal_bind
#define recvfrom bl_dns_question
#endif
