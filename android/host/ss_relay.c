/* Ported from back-on-air (https://github.com/xenophobentx/back-on-air),
 * commit 02f2ede5ff9f, src/tunnel.cpp. Copyright (c) 2026 xenophobentx.
 * MIT License, see THIRD_PARTY_NOTICES.md. Changes for this port: POSIX/C,
 * explicit lifetime, virtual interfaces restricted to an ONLINE session. */
#include "ss_relay.h"
#include "ss_relay_core.h"
#include <stdatomic.h>

#define PEERS 32
#define BRIDGES 64
#define PLAYER_BRIDGES 8
typedef struct { uint32_t vip; uint16_t remote, game, local; ss_socket fd; uint64_t used; } Bridge;
struct ss_relay {
    ss_mutex lock;
    ss_socket fd;
    struct sockaddr_in server;
    uint32_t vip, public_ip;
    uint8_t nonce[8], key[16];
    Policy policy;
    Peer peers[PEERS];
    uint64_t peer_used[PEERS];
    uint8_t game_ports[8192];
    unsigned dropped;
    int welcomed;
    Bridge bridges[BRIDGES];
    atomic_int stop, done;
    uint64_t hello_at;
};
static int game_port(ss_relay *r,uint16_t port)
{ return port && (r->game_ports[port/8] & (1u<<(port%8))); }
static void discard_bridge(Bridge *b)
{ if(b->vip) ss_close(b->fd); memset(b,0,sizeof *b); }
static Peer *peer_for(ss_relay *r,uint32_t vip,int create)
{
    if(!is_vip(vip) || vip==r->vip) return NULL;
    int slot=0;
    for(int i=0;i<PEERS;++i) {
        if(r->peers[i].vip==vip) { if(create) r->peer_used[i]=ss_ms(); return &r->peers[i]; }
        if(r->peer_used[i]<r->peer_used[slot]) slot=i;
    }
    if(!create) return NULL;
    for(int i=0;i<PEERS;++i) if(!r->peers[i].vip) { slot=i; break; }
    for(int i=0;i<BRIDGES;++i) if(r->bridges[i].vip==r->peers[slot].vip) discard_bridge(&r->bridges[i]);
    memset(&r->peers[slot],0,sizeof(Peer));
    r->peers[slot].vip=vip; r->peer_used[slot]=ss_ms(); return &r->peers[slot];
}
static Bridge *bridge_for(ss_relay *r,uint32_t vip,uint16_t remote,uint16_t game)
{
    if(!remote || !game_port(r,game) || !peer_for(r,vip,1)) return NULL;
    int slot=0,oldest=-1,count=0;
    for(int i=0;i<BRIDGES;++i) {
        Bridge *b=&r->bridges[i];
        if(b->vip==vip && b->remote==remote && b->game==game) { b->used=ss_ms(); return b; }
        if(b->used<r->bridges[slot].used) slot=i;
        if(b->vip==vip) {
            ++count;
            if(oldest<0 || b->used<r->bridges[oldest].used) oldest=i;
        }
    }
    if(count>=PLAYER_BRIDGES) slot=oldest;
    else for(int i=0;i<BRIDGES;++i) if(!r->bridges[i].vip) { slot=i; break; }
    ss_socket fd=socket(AF_INET,SOCK_DGRAM,0);
    if(fd==(ss_socket)-1) return NULL;
    struct sockaddr_in a=ss_addr(0x7f000001,0); socklen_t n=sizeof a;
    if(bind(fd,(struct sockaddr*)&a,sizeof a) || getsockname(fd,(struct sockaddr*)&a,&n) || ss_nonblock(fd)) { ss_close(fd); return NULL; }
    Bridge *b=&r->bridges[slot]; discard_bridge(b);
    *b=(Bridge){vip,remote,game,ntohs(a.sin_port),fd,ss_ms()}; return b;
}
static void emit(ss_relay *r,const void *p,size_t n,Endpoint to)
{
    if(r->policy==kAlways) { ++r->dropped; return; }
    struct sockaddr_in a=ss_addr(to.ip,to.port);
    sendto(r->fd,p,(int)n,0,(struct sockaddr*)&a,sizeof a);
}
static void server_emit(ss_relay *r,const void *p,size_t n)
{ sendto(r->fd,p,(int)n,0,(struct sockaddr*)&r->server,sizeof r->server); }
static void greeting(ss_relay *r)
{
    uint8_t p[kHelloLen]; uint32_t lan=0; uint16_t port=0;
    if(r->policy==kAuto) {
        /* A connected temporary socket selects the interface without sending. */
        ss_socket s=socket(AF_INET,SOCK_DGRAM,0); struct sockaddr_in a; socklen_t n=sizeof a;
        if(s!=(ss_socket)-1) { if(!connect(s,(struct sockaddr*)&r->server,sizeof r->server) && !getsockname(s,(struct sockaddr*)&a,&n)) lan=ntohl(a.sin_addr.s_addr); ss_close(s); }
        n=sizeof a; if(!getsockname(r->fd,(struct sockaddr*)&a,&n)) port=ntohs(a.sin_port);
    }
    make_hello(p,r->nonce,r->vip,lan,port,r->welcomed?r->key:NULL,r->policy==kAlways?kHelloRelayOnly:0);
    server_emit(r,p,sizeof p); r->hello_at=ss_ms();
}
static void deliver(ss_relay *r,uint32_t vip,uint16_t sport,uint16_t dport,const uint8_t *p,size_t n)
{
    if(!game_port(r,dport)) return;
    Bridge *b=bridge_for(r,vip,sport,dport);
    if(!b) return;
    struct sockaddr_in a=ss_addr(0x7f000001,dport);
    sendto(b->fd,(const char*)p,(int)n,0,(struct sockaddr*)&a,sizeof a);
}
static void receive_packet(ss_relay *r,const uint8_t *p,size_t n,Endpoint src,uint32_t now)
{
    int kind=kind_of(p,n);
    if(src.ip==ntohl(r->server.sin_addr.s_addr) && src.port==31122) {
        if(kind==WELCOME) {
            Welcome w={0};
            if(parse_welcome(p,n,r->nonce,&w) && !w.status && w.vip==r->vip) {
                memcpy(r->key,w.key,16); r->public_ip=w.pub_ip; r->welcomed=1;
            }
        } else if(kind==DELIVER) {
            Deliver d={0}; if(!parse_deliver(p,n,r->key,&d) || !game_port(r,d.dport)) return;
            Peer *peer=peer_for(r,d.src_vip,1); if(!peer) return;
            peer->relay_heard=true; deliver(r,d.src_vip,d.sport,d.dport,d.payload,d.n);
        } else if(kind==PEERINFO && r->policy==kAuto) {
            PeerInfo pi={0}; if(!parse_peerinfo(p,n,r->key,&pi)) return;
            Peer *peer=peer_for(r,pi.vip,0); if(!peer || pi.nonce!=peer->asked) return;
            peer_for(r,pi.vip,1);
            peer->pub=(Endpoint){pi.pub_ip,pi.pub_port}; peer->lan=(Endpoint){pi.lan_ip,pi.lan_port};
            memcpy(peer->pair_key,pi.pair_key,16); peer->have_info=true;
        }
        return;
    }
    if(r->policy!=kAuto || n<12) return;
    uint32_t vip=get32(p+4); Peer *peer=peer_for(r,vip,0); if(!peer || !peer->have_info) return;
    if(kind==PROBE) {
        uint8_t flags=0; if(check_probe(p,n,peer->pair_key,vip,r->vip,&flags)) { peer_for(r,vip,1); probe_seen(peer,src,flags,now); }
    } else if(kind==DATA && n>kDataHdr && n<=kDataHdr+kMaxPayload &&
              direct_fresh(peer,now) && endpoint_same(src,peer->direct))
        deliver(r,vip,get16(p+8),get16(p+10),p+kDataHdr,n-kDataHdr);
}
static SS_THREAD relay_worker(void *arg)
{
    ss_relay *r=arg; uint8_t p[1500],out[1500];
    while(!atomic_load(&r->stop)) {
        ss_lock(&r->lock); uint32_t now=(uint32_t)ss_ms();
        if(ss_ms()-r->hello_at>=20000) greeting(r);
        for(int budget=0;budget<64;++budget) {
            struct sockaddr_in a; socklen_t an=sizeof a;
            int n=(int)recvfrom(r->fd,(char*)p,sizeof p,0,(struct sockaddr*)&a,&an);
            if(n<=0) break;
            receive_packet(r,p,(size_t)n,(Endpoint){ntohl(a.sin_addr.s_addr),ntohs(a.sin_port)},now);
        }
        for(int i=0;i<BRIDGES;++i) {
            Bridge *b=&r->bridges[i]; if(!b->vip) continue;
            Peer *peer=peer_for(r,b->vip,0); if(!peer) continue;
            for(int budget=0;budget<8;++budget) {
                struct sockaddr_in a; socklen_t an=sizeof a;
                int n=(int)recvfrom(b->fd,(char*)p,sizeof p,0,(struct sockaddr*)&a,&an);
                if(n<=0) break;
                if(ntohl(a.sin_addr.s_addr)!=0x7f000001 || ntohs(a.sin_port)!=b->game || !game_port(r,b->game) || n>kMaxPayload) continue;
                b->used=ss_ms(); peer_for(r,b->vip,1);
                if(!peer->first_tx) peer->first_tx=now?now:1;
                Endpoint to={0}; size_t size;
                if(route(peer,r->policy,now,r->public_ip,&to)==kDirect) {
                    size=make_data(out,sizeof out,r->vip,b->game,b->remote,p,n); if(size) emit(r,out,size,to);
                } else { size=make_send(out,sizeof out,r->key,b->vip,b->game,b->remote,p,n); if(size) server_emit(r,out,size); }
            }
        }
        for(int i=0;i<PEERS;++i) {
            Peer *peer=&r->peers[i]; if(!peer->vip) continue;
            if(ask_due(peer,r->policy,now)) { peer->asked=now?now:1; make_peer(out,r->key,peer->vip,peer->asked); server_emit(r,out,kPeerLen); }
            if(probe_due(peer,r->policy,now)) {
                peer->probed=now; make_probe(out,peer->pair_key,r->vip,peer->vip,probe_flags(peer,now));
                if(endpoint_ok(peer->pub)) emit(r,out,kProbeLen,peer->pub);
                if(endpoint_ok(peer->lan) && !endpoint_same(peer->lan,peer->pub)) emit(r,out,kProbeLen,peer->lan);
                if(direct_fresh(peer,now) && !endpoint_same(peer->direct,peer->pub) && !endpoint_same(peer->direct,peer->lan)) emit(r,out,kProbeLen,peer->direct);
            }
        }
        ss_unlock(&r->lock); ss_sleep(2);
    }
    atomic_store(&r->done,1); return SS_THREAD_RETURN;
}
ss_relay *ss_relay_open(uint32_t server_ip,int always)
{
    ss_relay *r=calloc(1,sizeof *r); if(!r) return NULL;
    if(ss_mutex_init(&r->lock)) { free(r); return NULL; }
    r->fd=socket(AF_INET,SOCK_DGRAM,0); r->server=ss_addr(ntohl(server_ip),31122); r->policy=always?kAlways:kAuto;
    uint8_t random[2],p[1500]; Welcome w={0}; uint64_t deadline=0; struct sockaddr_in a=ss_addr(0,0);
    if(r->fd==(ss_socket)-1 || bind(r->fd,(struct sockaddr*)&a,sizeof a) || ss_nonblock(r->fd) || !ss_random(r->nonce,8) || !ss_random(random,2)) goto fail;
    r->vip=kNet|((uint32_t)random[0]<<8)|(1+random[1]%254);
    greeting(r); deadline=ss_ms()+1500;
    while(ss_ms()<deadline) {
        if(ss_ms()-r->hello_at>=400) greeting(r);
        if(!ss_readable(r->fd,20)) continue;
        socklen_t n=sizeof a; int size=(int)recvfrom(r->fd,(char*)p,sizeof p,0,(struct sockaddr*)&a,&n);
        if(a.sin_addr.s_addr!=server_ip || a.sin_port!=htons(31122) || size<=0) continue;
        if(parse_welcome(p,(size_t)size,r->nonce,&w) && !w.status && w.vip==r->vip) {
            memcpy(r->key,w.key,16); r->public_ip=w.pub_ip; r->welcomed=1;
            if(ss_start_thread(relay_worker,r)) return r;
            break;
        }
    }
fail:
    if(r->fd!=(ss_socket)-1) ss_close(r->fd);
    ss_mutex_destroy(&r->lock); memset(r,0,sizeof *r); free(r); return NULL;
}
void ss_relay_close(ss_relay *r)
{
    if(!r) return;
    atomic_store(&r->stop,1); while(!atomic_load(&r->done)) ss_sleep(1);
    ss_close(r->fd); for(int i=0;i<BRIDGES;++i) if(r->bridges[i].vip) ss_close(r->bridges[i].fd);
    ss_mutex_destroy(&r->lock); memset(r->key,0,sizeof r->key); free(r);
}
uint32_t ss_relay_virtual(ss_relay *r) { return r?htonl(r->vip):0; }
void ss_relay_forget_port(ss_relay *r,uint16_t port)
{
    if(!r || !port) return;
    port=ntohs(port); ss_lock(&r->lock); r->game_ports[port/8]&=(uint8_t)~(1u<<(port%8));
    for(int i=0;i<BRIDGES;++i) if(r->bridges[i].game==port) discard_bridge(&r->bridges[i]);
    ss_unlock(&r->lock);
}
int ss_relay_allows(ss_relay *r,uint32_t ip,uint16_t port)
{
    if(!r) return 0;
    int ok=0; ss_lock(&r->lock);
    for(int i=0;i<BRIDGES;++i) {
        Bridge *b=&r->bridges[i];
        if(b->vip && ip==htonl(0x7f000001) && port==htons(b->local) && game_port(r,b->game)) { ok=1; break; }
    }
    ss_unlock(&r->lock); return ok;
}
int ss_relay_redirect(ss_relay *r,uint32_t *ip,uint16_t *port,uint16_t source_port)
{
    if(!r) return is_vip(ntohl(*ip))?-1:0;
    ss_lock(&r->lock);
    uint16_t source=ntohs(source_port);
    if(source) r->game_ports[source/8]|=(uint8_t)(1u<<(source%8));
    if(!is_vip(ntohl(*ip))) {
        int blocked=r->policy==kAlways && !(*ip==r->server.sin_addr.s_addr &&
            (ntohs(*port)==31120 || ntohs(*port)==31121 || ntohs(*port)==31122)) && ntohl(*ip)!=0x7f000001;
        if(blocked) ++r->dropped;
        ss_unlock(&r->lock); return blocked?-1:0;
    }
    Bridge *b=bridge_for(r,ntohl(*ip),ntohs(*port),source);
    if(b) { *ip=htonl(0x7f000001); *port=htons(b->local); }
    ss_unlock(&r->lock); return b?1:-1;
}
void ss_relay_restore(ss_relay *r,uint32_t *ip,uint16_t *port)
{
    if(!r || ntohl(*ip)!=0x7f000001) return;
    ss_lock(&r->lock);
    for(int i=0;i<BRIDGES;++i) { Bridge *b=&r->bridges[i]; if(b->vip && b->local==ntohs(*port)) { *ip=htonl(b->vip); *port=htons(b->remote); break; } }
    ss_unlock(&r->lock);
}
