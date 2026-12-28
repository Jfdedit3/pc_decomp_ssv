#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#ifdef SS_ONLINE_PC_HEADER
#include "pc_platform.h"
#endif
#ifdef _WIN32
#ifndef SS_ONLINE_PC_HEADER
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#endif
typedef SOCKET ss_socket;
typedef int socklen_t;
typedef SRWLOCK ss_mutex;
#define SS_MUTEX_INIT SRWLOCK_INIT
#define ss_lock AcquireSRWLockExclusive
#define ss_unlock ReleaseSRWLockExclusive
#define ss_close closesocket
static inline int ss_mutex_init(ss_mutex *p) { InitializeSRWLock(p); return 0; }
static inline void ss_mutex_destroy(ss_mutex *p) { (void)p; }
static inline uint64_t ss_ms(void) { return GetTickCount64(); }
static inline void ss_sleep(unsigned ms) { Sleep(ms); }
static inline int ss_random(void *p, size_t n) { return BCryptGenRandom(NULL, p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0; }
static inline int ss_nonblock(ss_socket s) { u_long one = 1; return ioctlsocket(s, FIONBIO, &one); }
static inline int ss_readable(ss_socket s, unsigned ms) { fd_set r; FD_ZERO(&r); FD_SET(s, &r); struct timeval t = {(long)(ms/1000), (long)(ms%1000)*1000}; return select(0, &r, NULL, NULL, &t) > 0; }
static inline int ss_start_thread(LPTHREAD_START_ROUTINE fn, void *p) { HANDLE h = CreateThread(NULL, 0, fn, p, 0, NULL); if (!h) return 0; CloseHandle(h); return 1; }
#define SS_THREAD DWORD WINAPI
#define SS_THREAD_RETURN 0
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <poll.h>
#include <time.h>
#include <errno.h>
#include <sys/syscall.h>
typedef int ss_socket;
typedef pthread_mutex_t ss_mutex;
#define SS_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
#define ss_lock pthread_mutex_lock
#define ss_unlock pthread_mutex_unlock
#define ss_close close
static inline int ss_mutex_init(ss_mutex *p) { return pthread_mutex_init(p,NULL); }
static inline void ss_mutex_destroy(ss_mutex *p) { pthread_mutex_destroy(p); }
static inline uint64_t ss_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec*1000 + t.tv_nsec/1000000; }
static inline void ss_sleep(unsigned ms) { struct timespec t = {ms/1000, (long)(ms%1000)*1000000}; while (nanosleep(&t, &t) && errno == EINTR) {} }
static inline int ss_random(void *p, size_t n) { size_t at=0; while(at<n) { ssize_t r=syscall(SYS_getrandom,(char*)p+at,n-at,0); if(r<0 && errno==EINTR) continue; if(r<=0) return 0; at+=(size_t)r; } return 1; }
static inline int ss_nonblock(ss_socket s) { int f=fcntl(s,F_GETFL); return f < 0 ? -1 : fcntl(s,F_SETFL,f|O_NONBLOCK); }
static inline int ss_readable(ss_socket s, unsigned ms) { struct pollfd p={s,POLLIN,0}; return poll(&p,1,(int)ms)>0 && (p.revents&POLLIN); }
static inline int ss_start_thread(void *(*fn)(void*), void *p) { pthread_t t; if(pthread_create(&t,NULL,fn,p)) return 0; pthread_detach(t); return 1; }
#define SS_THREAD void *
#define SS_THREAD_RETURN NULL
#endif
static inline struct sockaddr_in ss_addr(uint32_t ip, uint16_t port) { struct sockaddr_in a; memset(&a,0,sizeof a); a.sin_family=AF_INET; a.sin_addr.s_addr=htonl(ip); a.sin_port=htons(port); return a; }
