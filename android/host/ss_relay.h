#pragma once
#include "ss_online_platform.h"
typedef struct ss_relay ss_relay;
ss_relay *ss_relay_open(uint32_t server_ip, int always);
void ss_relay_close(ss_relay *r);
uint32_t ss_relay_virtual(ss_relay *r);
int ss_relay_redirect(ss_relay *r, uint32_t *ip, uint16_t *port, uint16_t source_port);
void ss_relay_restore(ss_relay *r, uint32_t *ip, uint16_t *port);

void ss_relay_forget_port(ss_relay *r, uint16_t network_port);
int ss_relay_allows(ss_relay *r, uint32_t network_ip, uint16_t network_port);
