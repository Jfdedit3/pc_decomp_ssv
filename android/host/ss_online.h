#pragma once
#include <stdint.h>
/* No work, file access or networking occurs until explicitly enabled. */
int ss_online_configure(int enabled, const char *server, const char *name,
                        const char *policy, const char *private_dir);
int ss_online_enabled(void);
int ss_online_active(void);
int ss_online_is_server(uint32_t network_ip);
/* 1: handled, 0: ordinary lookup. A handled failure has address zero. */
int ss_online_resolve(const char *name, uint32_t *network_ip);
void ss_online_menu(void (*lifted)(void));
void ss_online_selected(int selected);
uint32_t ss_online_virtual(void);
int ss_online_redirect(uint32_t *network_ip, uint16_t *network_port, uint16_t source_port);
void ss_online_restore(uint32_t *network_ip, uint16_t *network_port);
const char *ss_online_login_name(void);
const char *ss_online_password(void);
void ss_online_stop(void);
int ss_online_entry(void);
int ss_online_notice(void);
void ss_online_before_save(void);

int ss_online_private_route(void);
int ss_online_allow_send(uint32_t network_ip, uint16_t network_port);
unsigned ss_online_dropped(void);
void ss_online_forget_port(uint16_t network_port);
