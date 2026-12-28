#include "host.h"
#include "ss_pad_labels.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd(uint32_t p) { return p>=0x10000 && void_vm_readable(p,4) ? MEM32(p) : 0; }
static int guest_text(uint32_t p, char *out, unsigned cap)
{
    for (unsigned i=0;i<cap;++i) {
        if (!p || !void_vm_readable(p+i,1)) return 0;
        out[i]=(char)MEM8(p+i);
        if (!out[i]) return 1;
    }
    return 0;
}
static uint32_t stable_text(const char *text)
{
    static struct { const char *text; uint32_t guest; } cache[256];
    static unsigned count, writer;
    /* Published entries are immutable; only a cache miss takes the writer lock. */
    unsigned filled = __atomic_load_n(&count, __ATOMIC_ACQUIRE);
    for (unsigned i=0;i<filled;++i) if (!strcmp(text,cache[i].text)) return cache[i].guest;
    while (__atomic_exchange_n(&writer, 1, __ATOMIC_ACQUIRE)) { }
    filled = __atomic_load_n(&count, __ATOMIC_RELAXED);
    uint32_t p = 0;
    for (unsigned i=0;i<filled;++i) if (!strcmp(text,cache[i].text)) {
        p = cache[i].guest;
        goto done;
    }
    if (filled==256) goto done;
    p=void_galloc((uint32_t)strlen(text)+1);
    if (!p) goto done;
    strcpy((char *)GPTR(p),text);
    cache[filled].text=text; cache[filled].guest=p;
    __atomic_store_n(&count, filled+1, __ATOMIC_RELEASE);
done:
    __atomic_store_n(&writer, 0, __ATOMIC_RELEASE);
    return p;
}
uint32_t ss_pad_dictionary(uint32_t key, int controls)
{
    if (!ss_pad_present() || (!controls && ss_pad_source_get()!=SS_PROMPT_PAD)) return 0;
    char name[64];
    if (!guest_text(key,name,sizeof name)) return 0;
    const char *lang=getenv("SS_GAME_LANGUAGE");
    const char *label=ss_pad_label(name,lang ? (unsigned)atoi(lang) : 1);
    return label ? stable_text(label) : 0;
}
uint32_t ss_pad_pov_key(uint32_t code, uint32_t degrees)
{
    if (ss_pad_present() && code==128 && degrees<=360 && degrees%45==0)
        return 0x100u+(degrees%360)/45;
    return code;
}
uint32_t ss_pad_binding_key(uint32_t kind, uint32_t code)
{
    static const char *keys[]={"SS_PAD_POV_0","SS_PAD_POV_1","SS_PAD_POV_2","SS_PAD_POV_3",
        "SS_PAD_POV_4","SS_PAD_POV_5","SS_PAD_POV_6","SS_PAD_POV_7"};
    return kind==2 && code>=0x100 && code<0x108 ? stable_text(keys[code-0x100]) : 0;
}
/* Select a presentation record only; the player's stored bindings are never written. */
extern int ss_pad_guest_player(void);
uint32_t ss_pad_hud_record(uint32_t fallback)
{
    unsigned source=ss_pad_source_get();
    if (source==SS_PROMPT_TOUCH || !ss_pad_present()) return fallback;
    unsigned kind=source==SS_PROMPT_PAD ? 0 : 1;
    unsigned index=source==SS_PROMPT_PAD ? (unsigned)ss_pad_guest_player() : 0;
    uint32_t input=rd(0xD57D68), count=rd(input+53100), list=rd(input+53104);
    if (!list || count>64) return fallback;
    for (unsigned i=0;i<count;++i) {
        uint32_t record=list+1412*i+1380;
        if (rd(record)==kind && rd(record+4)==index) return i;
    }
    return fallback;
}

static uint32_t scratch;
static void gfx_set(uint32_t root, const char *path, const char *text)
{
    snprintf((char *)GPTR(scratch),256,"%s",path);
    snprintf((char *)GPTR(scratch+288),128,"%s",text);
    memset(GPTR(scratch+256),0,16);
    MEM32(scratch+256)=4; MEM32(scratch+264)=scratch+288;
    uint32_t args[]={scratch,scratch+256,1};
    void_call_guest_this(rd(rd(root)+0x2C),root,3,args);
}
typedef struct { uint32_t layer, wrapper, root; } prompt_movie;

static prompt_movie prompt_target(void)
{
    uint32_t layer=rd(rd(rd(0xD584AC)+8)), wrapper=rd(layer+0x68);
    uint32_t root=rd(wrapper+4);
    if (!root || rd(root)!=0xC41CA4u) root=0;
    return (prompt_movie){layer,wrapper,root};
}

static int same_movie(prompt_movie a, prompt_movie b)
{
    return a.root && a.root==b.root && a.wrapper==b.wrapper && a.layer==b.layer;
}

enum cap_read { CAP_MOVIE_CHANGED, CAP_UNKNOWN, CAP_CONTRADICTION, CAP_LABEL, CAP_OTHER_TEXT };

/* Only CAP_OTHER_TEXT supplies a complete replacement for the saved original.
   A readable mismatch rules out the label even if the next page is absent. */
static enum cap_read read_cap(prompt_movie movie, const char *path, const char *label,
                              char *out, unsigned cap)
{
    snprintf((char *)GPTR(scratch),256,"%s",path);
    memset(GPTR(scratch+256),0,16);
    /* Seed with a null narrow string, without the 0x10 conversion request.
       An untouched output stays inconclusive even on AL success, while an
       explicitly returned tag zero is now distinguishable. */
    MEM32(scratch+256)=4;
    uint32_t args[]={scratch+256,scratch};
    uint32_t result=void_call_guest_this(rd(rd(movie.root)+0x30),movie.root,2,args);
    if (!same_movie(movie,prompt_target())) return CAP_MOVIE_CHANGED;
    /* sub_0098AA80 signals success in AL. Never use payload or tag on
       failure. sub_0098A870 emits unflagged tags 0..3 for non-strings,
       4 for narrow text and 5 for a separate wide conversion. The 0x10
       request bit is consumed on input, not a result mask. */
    if (!(result & 0xFFu)) return CAP_UNKNOWN;
    uint32_t type=MEM32(scratch+256);
    if (type<4) return CAP_CONTRADICTION;
    if (type!=4) return CAP_UNKNOWN;
    uint32_t text=MEM32(scratch+264);
    int matches=1;
    for (unsigned i=0;i<cap;++i) {
        uint32_t p=text+i;
        if (!text || p<text || !void_vm_readable(p,1))
            return matches ? CAP_UNKNOWN : CAP_CONTRADICTION;
        out[i]=(char)MEM8(p);
        if (matches && out[i]!=label[i]) matches=0;
        if (!out[i]) return matches ? CAP_LABEL : CAP_OTHER_TEXT;
    }
    return CAP_CONTRADICTION;
}

void ss_pad_prompts_frame(void)
{
    static prompt_movie owner;
    static unsigned remaining, language;
    static char original[2][5][128];
    static unsigned patched[2][5];
    static const char *bars[]={"main.bar_mc","main.barskew_mc"};
    static const char *buttons[]={"A","B","X","Y","START"};
    static const char *labels[]={"A","B","X","Y","Start"};
    int pad=ss_pad_source_get()==SS_PROMPT_PAD && ss_pad_present();
    if (!pad && !owner.root) return;

    /* Layer teardown releases the movie before clearing layer+0x68. A later
       matching address cannot prove a detached movie survived. */
    prompt_movie movie=prompt_target();
    if (!movie.root) goto forget;
    const char *lang=getenv("SS_GAME_LANGUAGE");
    unsigned current_language=lang ? (unsigned)atoi(lang) : 0;
    if (!same_movie(owner,movie) || language!=current_language) {
        if (!pad) goto forget;
        memset(patched,0,sizeof patched);
        owner=movie;
        language=current_language;
    }
    /* Stop GFx retries after four non-pad calls. Retain the originals for
       pad re-entry only while movie identity and language remain stable. */
    if (pad) remaining=4;
    else if (!remaining) return;
    else --remaining;
    if (!scratch) scratch=void_galloc(512);
    if (!scratch) goto forget;

    unsigned pending=0;
    for (unsigned b=0;b<2;++b) for (unsigned i=0;i<5;++i) {
        unsigned *owned=&patched[b][i];
        if (!pad && !*owned) continue;
        char path[128], current[128];
        snprintf(path,sizeof path,"%s.button%s_mc.icon_mc.keyText_txt.text",bars[b],buttons[i]);
        enum cap_read state=read_cap(movie,path,labels[i],current,sizeof current);
        if (state==CAP_MOVIE_CHANGED) goto forget;
        if (state==CAP_UNKNOWN || (pad && state==CAP_LABEL)) {
            pending |= *owned;
            continue;
        }
        *owned=0;
        if (pad) {
            if (state!=CAP_OTHER_TEXT) continue;
            strcpy(original[b][i],current);
        } else if (state!=CAP_LABEL) continue;
        gfx_set(movie.root,path,pad ? labels[i] : original[b][i]);
        if (!same_movie(movie,prompt_target())) goto forget;

        /* Only retry a compatible, incomplete read. A second observation
           cannot undo evidence that the game replaced this label. */
        for (unsigned attempt=0;attempt<2;++attempt) {
            state=read_cap(movie,path,labels[i],current,sizeof current);
            if (state==CAP_MOVIE_CHANGED) goto forget;
            if (state!=CAP_UNKNOWN) break;
        }
        *owned=state==CAP_LABEL;
        pending |= *owned;
    }
    if (pending) return;
forget:
    owner.root=0;
}
