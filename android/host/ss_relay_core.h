/* Ported from back-on-air (https://github.com/xenophobentx/back-on-air),
 * commit 02f2ede5ff9f, src/tunnel_core.h. Copyright (c) 2026 xenophobentx.
 * MIT License, see THIRD_PARTY_NOTICES.md. Changes for this port: C API. */
#pragma once
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>



// ---------------------------------------------------------------------------------------------- SHA-256 / HMAC
typedef struct { uint32_t h[8]; uint8_t buf[64]; uint64_t len; size_t n; } Sha256;
static inline void sha_init(Sha256 *s) {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memset(s, 0, sizeof *s);
    memcpy(s->h, iv, sizeof s->h);
}
static inline uint32_t R(uint32_t x, int k) { return (x >> k) | (x << (32-k)); }
static inline void sha_block(Sha256 *s, const uint8_t *p) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
        0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
        0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
        0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
        0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
        0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = ((uint32_t)(p[4 * i])) << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
      const uint32_t s0 = R(w[i - 15], 7) ^ R(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = R(w[i - 2], 17) ^ R(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], k = s->h[7];
    for (int i = 0; i < 64; i++) {
      const uint32_t t1 = k + (R(e, 6) ^ R(e, 11) ^ R(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
      const uint32_t t2 = (R(a, 2) ^ R(a, 13) ^ R(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      k = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    s->h[0] += a, s->h[1] += b, s->h[2] += c, s->h[3] += d, s->h[4] += e, s->h[5] += f, s->h[6] += g, s->h[7] += k;
}
static inline void sha_add(Sha256 *s, const void *data, size_t m) {
    const uint8_t* p = (const uint8_t*)data;
    s->len += m;
    while (m) {
      const size_t t = (64 - s->n) < m ? 64 - s->n : m;
      memcpy(s->buf + s->n, p, t);
      s->n += t, p += t, m -= t;
      if (s->n == 64) sha_block(s, s->buf), s->n = 0;
    }
}
static inline void sha_done(Sha256 *s, uint8_t out[32]) {
    const uint64_t bits = s->len * 8;
    const uint8_t one = 0x80, zero = 0;
    sha_add(s, &one, 1);
    while (s->n != 56) sha_add(s, &zero, 1);
    uint8_t l[8];
    for (int i = 0; i < 8; i++) l[i] = ((uint8_t)(bits >> (56 - 8 * i)));
    sha_add(s, l, 8);
    for (int i = 0; i < 8; i++)
      out[4 * i] = ((uint8_t)(s->h[i] >> 24)), out[4 * i + 1] = ((uint8_t)(s->h[i] >> 16)), out[4 * i + 2] = ((uint8_t)(s->h[i] >> 8)),
                out[4 * i + 3] = ((uint8_t)(s->h[i]));
}

// HMAC-SHA256 over two parts (header, payload), truncated to `outlen` bytes. Keys here are 16 bytes.
static inline void hmac(const uint8_t* key, size_t klen, const void* a, size_t alen, const void* b, size_t blen, uint8_t* out,
                 size_t outlen) {
  uint8_t k[64] = {0}, ip[64], op[64], inner[32], full[32];
  memcpy(k, key, klen < 64 ? klen : 64);
  for (int i = 0; i < 64; i++) ip[i] = k[i] ^ 0x36, op[i] = k[i] ^ 0x5c;
  Sha256 s; sha_init(&s);
  sha_add(&s, ip, 64);
  sha_add(&s, a, alen);
  if (blen) sha_add(&s, b, blen);
  sha_done(&s, inner);
  Sha256 o; sha_init(&o);
  sha_add(&o, op, 64);
  sha_add(&o, inner, 32);
  sha_done(&o, full);
  memcpy(out, full, outlen);
}

static inline bool same(const uint8_t* a, const uint8_t* b, size_t n) {  // constant time
  uint8_t d = 0;
  for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
  return d == 0;
}

// ---------------------------------------------------------------------------------------------- wire format
typedef enum { HELLO = 1, WELCOME, SEND, DELIVER, PEER, PEERINFO, PROBE, DATA } Kind;
enum { kVersion = 2 };
enum { kHelloLen = 48, kWelcomeLen = 39, kPeerLen = 52, kPeerInfoLen = 48, kProbeLen = 24 };
enum { kHdr = 20 };       // SEND / DELIVER header (with the mac)
enum { kDataHdr = 12 };   // DATA header
enum { kMaxPayload = 1400 };
enum { kNet = 0x0AFE0000 };  // 10.254.0.0/16, host order

static inline bool is_vip(uint32_t ip_host) { return (ip_host & 0xFFFF0000u) == kNet && (ip_host & 0xFF) != 0 && (ip_host & 0xFF) != 255; }
static inline void put32(uint8_t* p, uint32_t v) { p[0] = ((uint8_t)(v >> 24)), p[1] = ((uint8_t)(v >> 16)), p[2] = ((uint8_t)(v >> 8)), p[3] = ((uint8_t)(v)); }
static inline void put16(uint8_t* p, uint16_t v) { p[0] = ((uint8_t)(v >> 8)), p[1] = ((uint8_t)(v)); }
static inline uint32_t get32(const uint8_t* p) { return ((uint32_t)(p[0])) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static inline uint16_t get16(const uint8_t* p) { return ((uint16_t)(p[0] << 8 | p[1])); }
static inline void head(uint8_t* p, Kind k) { p[0] = 'S', p[1] = 'R', p[2] = kVersion, p[3] = k; }
static inline int kind_of(const uint8_t* p, size_t n) {
  return (n >= 4 && p[0] == 'S' && p[1] == 'R' && p[2] == kVersion) ? p[3] : 0;
}

// Addresses are host order (a.b.c.d = a<<24 ...) everywhere in this file.
// flags (byte 30, in the pad): kHelloRelayOnly = never hand this player's endpoints to a co-player (always).
enum { kHelloRelayOnly = 1 };
static inline size_t make_hello(uint8_t* o, const uint8_t nonce[8], uint32_t vip, uint32_t lan_ip, uint16_t lan_port,
                         const uint8_t* old_key, uint8_t flags) {
  memset(o, 0, kHelloLen);
  head(o, HELLO);
  memcpy(o + 4, nonce, 8);
  put32(o + 12, vip);
  put32(o + 16, lan_ip);
  put16(o + 20, lan_port);
  if (old_key) hmac(old_key, 16, o, 22, NULL, 0, o + 22, 8);
  o[30] = flags;
  return kHelloLen;
}

typedef struct {

  uint32_t vip, pub_ip;
  uint16_t pub_port;
  uint8_t status, key[16];
} Welcome;
static inline bool parse_welcome(const uint8_t* p, size_t n, const uint8_t nonce[8], Welcome* w) {
  if (n != kWelcomeLen || kind_of(p, n) != WELCOME || !same(p + 4, nonce, 8)) return false;
  w->vip = get32(p + 12);
  w->status = p[16];
  memcpy(w->key, p + 17, 16);
  w->pub_ip = get32(p + 33);
  w->pub_port = get16(p + 37);
  return true;
}

// SEND (tunnel -> server) and DELIVER (server -> tunnel) share one layout.
static inline size_t make_send(uint8_t* o, size_t cap, const uint8_t key[16], uint32_t dst_vip, uint16_t sport, uint16_t dport,
                        const uint8_t* payload, size_t n) {
  if (n == 0 || n > kMaxPayload || cap < kHdr + n) return 0;
  head(o, SEND);
  put32(o + 4, dst_vip);
  put16(o + 8, sport);
  put16(o + 10, dport);
  hmac(key, 16, o, 12, payload, n, o + 12, 8);
  memcpy(o + kHdr, payload, n);
  return kHdr + n;
}
typedef struct {

  uint32_t src_vip;
  uint16_t sport, dport;
  const uint8_t* payload;
  size_t n;
} Deliver;
static inline bool parse_deliver(const uint8_t* p, size_t n, const uint8_t key[16], Deliver* d) {
  if (n <= kHdr || n > kHdr + kMaxPayload || kind_of(p, n) != DELIVER) return false;
  uint8_t m[8];
  hmac(key, 16, p, 12, p + kHdr, n - kHdr, m, 8);
  if (!same(m, p + 12, 8)) return false;
  d->src_vip = get32(p + 4);
  d->sport = get16(p + 8);
  d->dport = get16(p + 10);
  d->payload = p + kHdr;
  d->n = n - kHdr;
  return is_vip(d->src_vip);
}

static inline size_t make_peer(uint8_t* o, const uint8_t key[16], uint32_t vip, uint32_t nonce) {
  memset(o, 0, kPeerLen);
  head(o, PEER);
  put32(o + 4, vip);
  put32(o + 8, nonce);
  hmac(key, 16, o, 12, NULL, 0, o + 12, 8);
  return kPeerLen;
}
typedef struct {

  uint32_t vip, nonce, pub_ip, lan_ip;
  uint16_t pub_port, lan_port;
  uint8_t pair_key[16];
} PeerInfo;
static inline bool parse_peerinfo(const uint8_t* p, size_t n, const uint8_t key[16], PeerInfo* pi) {
  if (n != kPeerInfoLen || kind_of(p, n) != PEERINFO) return false;
  uint8_t m[8];
  hmac(key, 16, p, 40, NULL, 0, m, 8);
  if (!same(m, p + 40, 8)) return false;
  pi->vip = get32(p + 4);
  pi->nonce = get32(p + 8);
  pi->pub_ip = get32(p + 12);
  pi->pub_port = get16(p + 16);
  pi->lan_ip = get32(p + 18);
  pi->lan_port = get16(p + 22);
  memcpy(pi->pair_key, p + 24, 16);
  return true;
}

static inline size_t make_probe(uint8_t* o, const uint8_t pair_key[16], uint32_t from, uint32_t to, uint8_t flags) {
  memset(o, 0, kProbeLen);
  head(o, PROBE);
  put32(o + 4, from);
  put32(o + 8, to);
  o[12] = flags;
  hmac(pair_key, 16, o, 16, NULL, 0, o + 16, 8);
  return kProbeLen;
}
// -> true when it is a probe from `from` to `me` signed with the pair key; *flags gets its flags.
static inline bool check_probe(const uint8_t* p, size_t n, const uint8_t pair_key[16], uint32_t from, uint32_t me, uint8_t* flags) {
  if (n != kProbeLen || kind_of(p, n) != PROBE || get32(p + 4) != from || get32(p + 8) != me) return false;
  uint8_t m[8];
  hmac(pair_key, 16, p, 16, NULL, 0, m, 8);
  if (!same(m, p + 16, 8)) return false;
  *flags = p[12];
  return true;
}

static inline size_t make_data(uint8_t* o, size_t cap, uint32_t from, uint16_t sport, uint16_t dport, const uint8_t* payload, size_t n) {
  if (n == 0 || n > kMaxPayload || cap < kDataHdr + n) return 0;
  head(o, DATA);
  put32(o + 4, from);
  put16(o + 8, sport);
  put16(o + 10, dport);
  memcpy(o + kDataHdr, payload, n);
  return kDataHdr + n;
}

// ---------------------------------------------------------------------------------------------- route policy
typedef enum { kOff, kAuto, kAlways } Policy;
static inline Policy parse_policy(const char* v) {
  // Default auto (1.0.5, SSPC-41): no line, an empty value or a misspelt one is auto; only an explicit off is off.
  if (!v || !*v) return kAuto;
  if (!strcmp(v, "off") || !strcmp(v, "false") || !strcmp(v, "0") || !strcmp(v, "direct")) return kOff;
  if (!strcmp(v, "always") || !strcmp(v, "only") || !strcmp(v, "force")) return kAlways;
  return kAuto;
}
static inline const char* policy_name(Policy p) { return p == kOff ? "off" : p == kAlways ? "always" : "auto"; }

enum { kRelayAfterMs = 2000 };    // Takedawn XR_RELAY_AFTER_MS
enum { kProbeFastMs = 500 };      // HELLO_FAST_MS
enum { kProbeKeepMs = 15000 };    // HELLO_KEEP_MS
enum { kProbeFastForMs = 20000 }; // XR_RELAY_DIRECT_FAST_MS
enum { kDirectStaleMs = 30000 };  // LEARNED_STALE_MS
enum { kPeerAskMs = 1000 };       // PEER query repeat until PEERINFO

typedef struct {

  uint32_t ip;  // host order
  uint16_t port;
} Endpoint;

static inline bool endpoint_ok(Endpoint e) { return e.ip && e.port; }
static inline bool endpoint_same(Endpoint a, Endpoint b) { return a.ip == b.ip && a.port == b.port; }

typedef enum { kNone, kRelay, kDirect } Via;

// One co-player, keyed by its virtual address. All times are a millisecond clock (GetTickCount on Windows).
typedef struct {

  uint32_t vip;
  uint32_t first_tx;   // first datagram of the game to this peer (Takedawn's member_at); 0 = none yet
  bool have_info;  // PEERINFO came: endpoints and the pair key
  Endpoint pub, lan;
  uint8_t pair_key[16];
  uint32_t asked;        // last PEER query
  uint32_t probed;       // last probe round
  Endpoint direct;           // where its valid probes come from (learned)
  uint32_t direct_heard; // last valid probe from it
  bool hears_us;     // its last probe had bit 0
  bool relay_heard;  // it reached us through the relay
  Via via;      // last route used (for the change log)
} Peer;

// The endpoint a direct guess goes to before anything is learned: LAN when both share a public address, else public.
static inline Endpoint guess(const Peer *p, uint32_t my_pub_ip) {
  if (endpoint_ok(p->lan) && p->pub.ip == my_pub_ip) return p->lan;
  return endpoint_ok(p->pub) ? p->pub : p->lan;
}
static inline bool direct_fresh(const Peer *p, uint32_t now) { return endpoint_ok(p->direct) && now - p->direct_heard < kDirectStaleMs; }
static inline bool direct_both_ways(const Peer *p, uint32_t now) { return direct_fresh(p, now) && p->hears_us; }

// Where the game's next datagram to this peer goes. *to = the direct endpoint for kDirect.
static inline Via route(const Peer *p, Policy pol, uint32_t now, uint32_t my_pub_ip, Endpoint* to) {
  if (pol == kAlways) return kRelay;
  if (direct_both_ways(p, now)) return *to = p->direct, kDirect;
  if (p->relay_heard) return kRelay;  // answer in kind
  if (p->have_info && p->first_tx && now - p->first_tx < kRelayAfterMs) {
    *to = direct_fresh(p, now) ? p->direct : guess(p, my_pub_ip);
    if (endpoint_ok(*to)) return kDirect;
  }
  return kRelay;
}

// Probe flags we put in our probes to this peer: bit 0 when its probes reach us (both-ways rule, Takedawn BO-381).
static inline uint8_t probe_flags(const Peer *p, uint32_t now) { return direct_fresh(p, now) ? 1 : 0; }
// A probe round is due (auto only): fast for 20 s after the first datagram, then every 15 s.
static inline bool probe_due(const Peer *p, Policy pol, uint32_t now) {
  if (pol != kAuto || !p->have_info || !p->first_tx) return false;
  const uint32_t every = (now - p->first_tx < kProbeFastForMs || !direct_both_ways(p, now)) ? kProbeFastMs : kProbeKeepMs;
  return !p->probed || now - p->probed >= every;
}
static inline bool ask_due(const Peer *p, Policy pol, uint32_t now) {
  return pol == kAuto && !p->have_info && p->first_tx && (!p->asked || now - p->asked >= kPeerAskMs);
}
// A valid probe from `src`: learn the endpoint.
static inline void probe_seen(Peer *p, Endpoint src, uint8_t flags, uint32_t now) {
  p->direct = src;
  p->direct_heard = now;
  p->hears_us = flags & 1;
}


