#include "captive_dns.h"
#include <esp_wifi.h>

// Constrain the upstream wildcard listener to the provisioning interface.
int bl_portal_bind(int fd, const struct sockaddr *address, socklen_t len){
 esp_netif_ip_info_t ap;
 if(len!=sizeof(struct sockaddr_in)||esp_netif_get_ip_info(esp_netif_create_default_wifi_ap(),&ap)!=ESP_OK || !ap.ip.addr) return -1;
 struct sockaddr_in addr=*(const struct sockaddr_in *)address;
 addr.sin_addr.s_addr=ap.ip.addr;
 struct timeval timeout={0,80000};
 lwip_setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
 return lwip_bind(fd,(const struct sockaddr*)&addr,len);
}

// DnsServer appends a 16-byte A record in place. Drop malformed questions
// and remove EDNS additional records so the answer follows the question.
ssize_t bl_dns_question(int fd,void *buf,size_t len,int flags,struct sockaddr *src,socklen_t *sl){
 unsigned char *q=buf;
 int n=lwip_recvfrom(fd,buf,len,flags,src,sl);
 if(n<17 || (q[2]&128) || q[4] || q[5]!=1) return -1;
 size_t p=12;
 while (p<(size_t)n && q[p]) { if(q[p]>63) return -1; p+=1+q[p]; }
 p+=5;
 if(p>(size_t)n || p+16>len) return -1;
 for(unsigned i=6;i<12;i++) q[i]=0;
 return p;
}
