/* Split/Second Xbox template 0 mapping. Pure helpers shared by the host test.
 * Java sends XInput mask bits; DI order is A,B,X,Y,LB,RB,Back,Start,LS,RS.
 * A: PP1/accept; B: PP2/back; Y: camera; Start: pause; X: menu auxiliary.
 * Look back is touch DPAD_DOWN while driving, translated by Java to RY+.
 * X steering, Z=(LT-RT), RX/RY camera. No separate handbrake is known.
 */
#ifndef SPLITSECOND_PAD_H
#define SPLITSECOND_PAD_H
#include <stdint.h>
#include <string.h>
#include <math.h>
typedef struct { uint16_t buttons; float lx,ly,rx,ry,lt,rt; } ss_pad_source;
static inline float ss_clamp(float v,float lo,float hi) { return fmaxf(lo,fminf(hi,v)); }
static inline int16_t ss_axis(float v) { return (int16_t)lrintf(ss_clamp(v,-1,1)*32767); }
static inline float ss_stronger(float a,float b) { return fabsf(a)>=fabsf(b)?a:b; }
static inline ss_pad_source ss_pad_merge(ss_pad_source a,ss_pad_source b)
{
    return (ss_pad_source){a.buttons|b.buttons,ss_stronger(a.lx,b.lx),ss_stronger(a.ly,b.ly),
        ss_stronger(a.rx,b.rx),ss_stronger(a.ry,b.ry),fmaxf(a.lt,b.lt),fmaxf(a.rt,b.rt)};
}
/* Brake help before corners: it takes the gas that the immersive layout gives by itself and brakes instead. Without that
 * gas (a gamepad, the game drives) or with the player's own brake nothing changes. help: ss_brake_step(). */
static inline ss_pad_source ss_pad_brake_help(ss_pad_source touch,float help)
{
    if(help>=1 && touch.rt>.5f && touch.lt<.5f) { touch.lt=ss_clamp(help-1,0,1); touch.rt=0; }
    return touch;
}
static inline void ss_pad_dijoystate(ss_pad_source p,uint8_t out[272])
{
    memset(out,0,272);
    int32_t axes[6]={ss_axis(p.lx),ss_axis(p.ly),ss_axis(p.lt-p.rt),ss_axis(p.rx),ss_axis(p.ry),0};
    memcpy(out,axes,sizeof axes);
    uint32_t pov=0xffffffffu;
    int x=((p.buttons&8)!=0)-((p.buttons&4)!=0), y=((p.buttons&2)!=0)-((p.buttons&1)!=0);
    if(x||y) pov=(uint32_t)(lrint(atan2((double)x,(double)-y)*18000/3.141592653589793)+36000)%36000;
    for(int i=0;i<4;++i) { uint32_t v=i?0xffffffffu:pov; memcpy(out+32+4*i,&v,4); }
    const uint16_t bits[10]={0x1000,0x2000,0x4000,0x8000,0x100,0x200,0x20,0x10,0x40,0x80};
    for(int i=0;i<10;++i) out[48+i]=(p.buttons&bits[i])?0x80:0;
}
#endif
