/* Ported from back-on-air (https://github.com/xenophobentx/back-on-air),
 * commit 02f2ede5ff9f, src/online_login.cpp, online_text.h, online_conf.h.
 * Copyright (c) 2026 xenophobentx. MIT License, see THIRD_PARTY_NOTICES.md.
 * Changes for this port: explicit opt-in, private key, async DNS, guest ABI. */
#include "ss_online.h"
#include "ss_relay.h"
#include "ss_relay_core.h"
#include <stdatomic.h>
#include <ctype.h>
#ifndef SS_ONLINE_PC
#include "host.h"
#endif

static ss_mutex online_lock=SS_MUTEX_INIT;
static atomic_int enabled, active, selected, resolving;
static atomic_uint server_address;
static char server_name[254], login_name[17], password[25];
static ss_relay *relay;
static int relay_attempted, relay_always;
static _Atomic uint64_t retry_at;
static atomic_int notice;
static atomic_uint dropped;
static _Atomic uint64_t confirm_at;
static void start_resolve(int refresh);

int ss_online_notice(void) { return atomic_exchange(&notice,0); }
static atomic_int address_fixed;
int ss_online_entry(void)
{
    if(!ss_online_enabled()) { atomic_store(&notice,1); return 0; }
    ss_online_selected(0);
    ss_lock(&online_lock); atomic_store(&address_fixed,0); ss_unlock(&online_lock);
    atomic_store(&retry_at,0); start_resolve(1);
    ss_online_selected(1);
#ifndef SS_ONLINE_PC
    void_blocking_begin();
#endif
    uint64_t deadline=ss_ms()+1500;
    while(atomic_load(&resolving) && ss_ms()<deadline) ss_sleep(10);
    ss_lock(&online_lock);
    atomic_store(&address_fixed,1);   /* serialize freeze with DNS publication */
    ss_unlock(&online_lock);
    uint32_t vip=relay_always?ss_online_virtual():0;
#ifndef SS_ONLINE_PC
    void_blocking_end();
#endif
    if(!atomic_load(&server_address) || (relay_always && !vip)) { ss_online_stop(); atomic_store(&notice,2); return 0; }
    atomic_store(&active,1); return 1;
}

static SS_THREAD resolve_worker(void *arg)
{
    (void)arg; struct addrinfo hints={0},*found=NULL; hints.ai_family=AF_INET; hints.ai_socktype=SOCK_DGRAM;
    uint32_t ip=0;
    if(!getaddrinfo(server_name,NULL,&hints,&found) && found) ip=((struct sockaddr_in*)found->ai_addr)->sin_addr.s_addr;
    if(found) freeaddrinfo(found);
    ss_lock(&online_lock);
    if(ip && (!atomic_load(&address_fixed) || !atomic_load(&server_address))) atomic_store(&server_address,ip);
    ss_unlock(&online_lock);
    atomic_store(&resolving,0); return SS_THREAD_RETURN;
}
static void start_resolve(int refresh)
{
    if(!atomic_load(&enabled) || (!refresh && atomic_load(&server_address)) || ss_ms()<atomic_load(&retry_at)) return;
    int no=0; if(!atomic_compare_exchange_strong(&resolving,&no,1)) return;
    atomic_store(&retry_at,ss_ms()+5000);
    if(!ss_start_thread(resolve_worker,NULL)) atomic_store(&resolving,0);
}
static int load_key(const char *dir,uint8_t key[32])
{
    if(!dir || !*dir) return 0;
    char path[1024],tmp[1056];
    if(snprintf(path,sizeof path,"%s/splitsecond-online.key",dir)>=(int)sizeof path) return 0;
    if(snprintf(tmp,sizeof tmp,"%s.tmp",path)>=(int)sizeof tmp) return 0;
#ifdef _WIN32
    HANDLE f=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(f!=INVALID_HANDLE_VALUE) {
        DWORD n=0; LARGE_INTEGER size;
        int sized=GetFileSizeEx(f,&size),ok=sized && size.QuadPart==32 && ReadFile(f,key,32,&n,NULL) && n==32;
        CloseHandle(f); if(ok) return 1;
        if(!sized || size.QuadPart==32) return 0;
    } else if(GetLastError()!=ERROR_FILE_NOT_FOUND) return 0;
    if(!ss_random(key,32)) return 0;
    f=CreateFileA(tmp,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if(f==INVALID_HANDLE_VALUE) return 0;
    DWORD n=0; int ok=WriteFile(f,key,32,&n,NULL) && n==32 && FlushFileBuffers(f);
    if(!CloseHandle(f)) ok=0;
    if(ok) ok=MoveFileExA(tmp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    if(!ok) DeleteFileA(tmp); return ok;
#else
    int f=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if(f>=0) {
        struct stat st; int safe=!fstat(f,&st) && S_ISREG(st.st_mode) && st.st_uid==getuid() && !(st.st_mode&077);
        int ok=safe && st.st_size==32;
        size_t at=0; while(ok && at<32) { ssize_t n=read(f,key+at,32-at); if(n<0 && errno==EINTR) continue; if(n<=0) { ok=0; break; } at+=(size_t)n; }
        close(f); if(ok) return 1;
        if(!safe || st.st_size==32) return 0;
    } else if(errno!=ENOENT) return 0;
    if(!ss_random(key,32)) return 0;
    f=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC|O_NOFOLLOW,0600); if(f<0) return 0;
    size_t at=0; int ok=1; while(at<32) { ssize_t n=write(f,key+at,32-at); if(n<0 && errno==EINTR) continue; if(n<=0) {ok=0;break;} at+=(size_t)n; }
    if(fsync(f)) ok=0;
    if(close(f)) ok=0;
    if(ok && rename(tmp,path)) ok=0;
    if(!ok) unlink(tmp); return ok;
#endif
}
int ss_online_configure(int on,const char *server,const char *name,const char *policy,const char *private_dir)
{
    if(!on) return !atomic_load(&enabled);
    if(atomic_load(&enabled) || !server || !*server || strlen(server)>=sizeof server_name) return 0;
    size_t label=0;
    for(const unsigned char *p=(const unsigned char*)server;;++p) {
        unsigned char c=*p;
        if(!c || c=='.') {
            if(!label || label>63 || p[-1]=='-') return 0;
            label=0; if(!c) break;
        } else {
            if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||(label && c=='-'))) return 0;
            ++label;
        }
    }
    size_t n=name?strlen(name):0;
    if(n>12) return 0;
    for(size_t i=0;i<n;++i) {
        unsigned char c=(unsigned char)name[i];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||(i && strchr(" ._-",c)))) return 0;
    }
    if(n && name[n-1]==' ') return 0;
    uint8_t key[32],mac[32]; if(!load_key(private_dir,key)) return 0;
    if(n) memcpy(login_name,name,n); else { memcpy(login_name,"Racer",5); n=5; }
    const char *tag_msg="split-second-online tag none",*pw_msg="split-second-online password none";
    hmac(key,32,tag_msg,strlen(tag_msg),NULL,0,mac,32); login_name[n++]='-';
    const char *tags="23456789ABCDEFGHJKLMNPQRSTUVWXYZ",*pw="abcdefghijkmnpqrstuvwxyz23456789";
    for(int i=0;i<3;++i) login_name[n++]=tags[mac[i]&31]; login_name[n]=0;
    hmac(key,32,pw_msg,strlen(pw_msg),NULL,0,mac,32);
    for(int i=0;i<24;++i) password[i]=pw[mac[i]&31]; password[24]=0;
    memset(key,0,sizeof key); memset(mac,0,sizeof mac);
    strcpy(server_name,server); relay_always=policy && !strcmp(policy,"always");
    atomic_store(&enabled,1); start_resolve(0); return 1;
}
int ss_online_enabled(void) { return atomic_load(&enabled); }
int ss_online_active(void) { return atomic_load(&active); }
int ss_online_is_server(uint32_t ip) { return ss_online_enabled() && ip && ip==atomic_load(&server_address); }
const char *ss_online_login_name(void) { return login_name; }
const char *ss_online_password(void) { return password; }
int ss_online_resolve(const char *name,uint32_t *ip)
{
    if(!ss_online_enabled() || !name) return 0;
    size_t n=strlen(name); const char *suffix=".quazal.net"; size_t k=strlen(suffix);
    if(n<k) return 0;
    for(size_t i=0;i<k;++i) if(tolower((unsigned char)name[n-k+i])!=suffix[i]) return 0;
    start_resolve(0); *ip=atomic_load(&server_address); return 1;
}
void ss_online_selected(int on)
{
    if(!ss_online_enabled()) return;
    atomic_store(&selected,!!on);
    if(!on) { atomic_store(&confirm_at,0); atomic_store(&active,0); ss_lock(&online_lock); ss_relay_close(relay); relay=NULL; relay_attempted=0; ss_unlock(&online_lock); }
}
uint32_t ss_online_virtual(void)
{
    if(!ss_online_enabled() || !atomic_load(&selected)) return 0;
    ss_lock(&online_lock);
    if(!atomic_load(&selected)) { ss_unlock(&online_lock); return 0; }
    uint32_t ip=atomic_load(&server_address);
    if(!relay_attempted && ip) {
        relay_attempted=1; relay=ss_relay_open(ip,relay_always);
        /* Early interface lookups pin only a successful relay snapshot. */
        if(relay) atomic_store(&address_fixed,1);
    }
    uint32_t vip=ss_relay_virtual(relay); ss_unlock(&online_lock); return vip;
}
int ss_online_redirect(uint32_t *ip,uint16_t *port,uint16_t source_port)
{
    if(!ss_online_enabled() || !atomic_load(&selected)) return 0;
    ss_lock(&online_lock); int result=ss_relay_redirect(relay,ip,port,source_port); ss_unlock(&online_lock);
    if(result<0) { atomic_fetch_add(&dropped,1); return result; }
    return ss_online_allow_send(*ip,*port)?result:-1;
}
int ss_online_private_route(void)
{ return ss_online_enabled() && atomic_load(&selected) && relay_always; }
unsigned ss_online_dropped(void) { return atomic_load(&dropped); }
int ss_online_allow_send(uint32_t ip,uint16_t port)
{
    if(!ss_online_private_route()) return 1;
    if(ss_online_is_server(ip) && (ntohs(port)==31120 || ntohs(port)==31121 || ntohs(port)==31122)) return 1;
    ss_lock(&online_lock); int ok=ss_relay_allows(relay,ip,port); ss_unlock(&online_lock);
    if(!ok) atomic_fetch_add(&dropped,1);
    return ok;
}
void ss_online_forget_port(uint16_t port)
{
    if(!ss_online_enabled()) return;
    ss_lock(&online_lock); ss_relay_forget_port(relay,port); ss_unlock(&online_lock);
}
void ss_online_restore(uint32_t *ip,uint16_t *port)
{
    if(!ss_online_enabled()) return;
    ss_lock(&online_lock); ss_relay_restore(relay,ip,port); ss_unlock(&online_lock);
}
void ss_online_stop(void)
{
    ss_online_selected(0); atomic_store(&active,0);
    /* DNS thread only accesses immutable configuration; do not erase it under getaddrinfo. */
}
#ifndef SS_ONLINE_PC
static uint32_t read32(uint32_t p) { return p && void_vm_readable(p,4)?MEM32(p):0; }
static int same_string(uint32_t p,const char *s)
{ size_t n=strlen(s)+1; return p && void_vm_readable(p,(uint32_t)n) && !memcmp(GPTR(p),s,n); }
static void set_string(uint32_t fn,uint32_t obj,const char *s)
{
    uint32_t text=void_galloc((uint32_t)strlen(s)+1); if(!text) return;
    strcpy(GPTR(text),s); void_call_guest_this(fn,obj,1,&text); void_gfree(text);
}
void ss_online_before_save(void)
{
    if(ss_online_enabled()) return;
    uint32_t obj=read32(0xD8B7E4); if(!obj) return;
    struct recomp_cpu saved=*void_cpu();
    set_string(0x5E2930,obj,""); set_string(0xA25D50,obj,"");
    *void_cpu()=saved;
}
static void online_lifetime(uint32_t self,uint32_t obj,uint32_t state,int pending,int refused)
{
    int local=obj && read32(obj+0xB0)==1;
    uint32_t screens=read32(0xD584A4),count=read32(screens+0x24);
    int top=count && read32(read32(screens+0x28)+4*(count-1))==read32(self+0xE8);
    int idle=state==2 && read32(obj+0x21C)!=1 && !read32(self+0x134) && !(read32(self+0x138)&0xFF) && top && !pending;
    if(local || idle || refused) ss_online_stop();
    else atomic_store(&active,atomic_load(&selected));
}
void ss_online_menu(void (*lifted)(void))
{
    static unsigned confirms,failures;
    uint32_t self=g_ecx,before=read32(self+0x90),obj=read32(0xD8B7E4);
    struct recomp_cpu saved=*void_cpu();
    if(ss_online_enabled() && before==4 && !atomic_load(&selected) && !ss_online_entry()) { MEM32(self+0x90)=2; before=2; }
    if(ss_online_enabled() && before==2) {
        if(!obj) obj=void_call_guest(0xA28A70,0,NULL,0);
        if(obj && !read32(obj+0x18) && read32(obj+0x21C)!=1) {
            if(!same_string(read32(obj+0x10),login_name)) set_string(0x5E2930,obj,login_name);
            if(!same_string(read32(obj+0x14),password)) set_string(0xA25D50,obj,password);
        }
    } else if(!ss_online_enabled() && obj && !read32(obj+0x18) && read32(obj+0x21C)!=1) {
        if(!same_string(read32(obj+0x10),"")) set_string(0x5E2930,obj,"");
        if(!same_string(read32(obj+0x14),"")) set_string(0xA25D50,obj,"");
    }
    if(ss_online_enabled()) online_lifetime(self,obj,before,confirm_at!=0,0);
    *void_cpu()=saved; lifted();
    if(!ss_online_enabled()) return;
    saved=*void_cpu();
    uint32_t after=read32(self+0x90); obj=read32(0xD8B7E4);
    if(after==4 && !atomic_load(&selected) && !ss_online_entry()) { MEM32(self+0x90)=2; *void_cpu()=saved; return; }
    int signed_in=obj && read32(obj+0x18), busy=obj && read32(obj+0x21C)==1;
    uint32_t error=read32(obj+0x148);
    int ours=obj && same_string(read32(obj+0x10),login_name);
    if(before==4 && after==2 && !signed_in && ours) {
        if(error==0x29A && confirms<3) confirm_at=ss_ms();
        else if(error!=0x29A && failures++<3) void_log("[online] sign-in failed: %08X",error);
    }
    if(confirm_at && ss_ms()-confirm_at>=300) {
        uint32_t popup=read32(0xD584B0);
        if(after==2 && !signed_in && !busy && ours && error==0x29A && popup && (int32_t)read32(popup+0x4C)>=0) {
            uint32_t answer=0x10001; confirm_at=0; ++confirms; void_call_guest(0x47E870,1,&answer,0);
        } else if(after!=2 || signed_in || !ours || (popup && (int32_t)read32(popup+0x4C)<0) || ss_ms()-confirm_at>3000) confirm_at=0;
    }
    /* The create-account question is part of the ONLINE transaction. */
    after=read32(self+0x90); signed_in=obj && read32(obj+0x18); busy=obj && read32(obj+0x21C)==1;
    uint32_t popup=read32(0xD584B0);
    int question=confirm_at || (before==4 && after==2 && error==0x29A && confirms<3 && popup && (int32_t)read32(popup+0x4C)>=0);
    int refused=before==4 && after==2 && !signed_in && !question;
    online_lifetime(self,obj,after,question,refused);
    if(!atomic_load(&selected)) confirm_at=0;
    *void_cpu()=saved;
}
#else
void ss_online_menu(void (*lifted)(void)) { lifted(); }
void ss_online_before_save(void) { }
#endif
