#include "ss_pad_labels.h"
#include <string.h>

static unsigned prompt_source, prompt_slot, connected_mask;
const char *ss_pad_button_name(unsigned button)
{
    static const char *names[] = {"A", "B", "X", "Y", "LB", "RB", "Back", "Start", "LS", "RS"};
    return button < 10 ? names[button] : 0;
}
const char *ss_pad_object_name(unsigned object)
{
    static const char *names[] = {"LS X", "LS Y", "LT / RT", "RS X", "RS Y", "Axis RZ", "D-pad"};
    return object < 7 ? names[object] : ss_pad_button_name(object - 7);
}
/* Directions use the game's LANG order. Diagonals are explicit to keep natural word order. */
static const char *directions[7][8] = {
    {"up", "up-right", "right", "down-right", "down", "down-left", "left", "up-left"},
    {"haut", "haut-droite", "droite", "bas-droite", "bas", "bas-gauche", "gauche", "haut-gauche"},
    {"su", "su-destra", "destra", "giù-destra", "giù", "giù-sinistra", "sinistra", "su-sinistra"},
    {"oben", "oben rechts", "rechts", "unten rechts", "unten", "unten links", "links", "oben links"},
    {"arriba", "arriba-derecha", "derecha", "abajo-derecha", "abajo", "abajo-izquierda", "izquierda", "arriba-izquierda"},
    {"вверх", "вверх-вправо", "вправо", "вниз-вправо", "вниз", "вниз-влево", "влево", "вверх-влево"},
    {"góra", "góra-prawo", "prawo", "dół-prawo", "dół", "dół-lewo", "lewo", "góra-lewo"}
};
/* Stable strings: callers can retain names across frames and language changes. */
static char directional[7][3][8][96];
static unsigned initialized;
static void init_names(void)
{
    if (__atomic_load_n(&initialized, __ATOMIC_ACQUIRE) == 2) return;
    unsigned empty = 0;
    if (!__atomic_compare_exchange_n(&initialized, &empty, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        while (__atomic_load_n(&initialized, __ATOMIC_ACQUIRE) != 2) { }
        return;
    }
    const char *prefix[] = {"LS ", "RS ", "D-pad "};
    for (unsigned l=0;l<7;++l) for (unsigned p=0;p<3;++p) for (unsigned d=0;d<8;++d) {
        strcpy(directional[l][p][d], prefix[p]);
        strcat(directional[l][p][d], directions[l][d]);
    }
    __atomic_store_n(&initialized, 2, __ATOMIC_RELEASE);
}
const char *ss_pad_label(const char *key, unsigned language)
{
    if (!key) return 0;
    if (!strncmp(key,"JOY_BUTTON_",11)) {
        unsigned n=0; const char *p=key+11;
        if (!*p) return 0;
        for (;*p;++p) { if (*p<'0' || *p>'9' || n>100) return 0; n=n*10+(unsigned)(*p-'0'); }
        return n ? ss_pad_button_name(n-1) : 0;
    }
    if (!strcmp(key,"JOY_AXIS_ZPOS")) return "LT";
    if (!strcmp(key,"JOY_AXIS_ZNEG")) return "RT";
    unsigned stick=0, dir=8;
    if (!strcmp(key,"JOY_AXIS_XPOS")) dir=2;
    else if (!strcmp(key,"JOY_AXIS_XNEG")) dir=6;
    else if (!strcmp(key,"JOY_AXIS_YPOS")) dir=4;
    else if (!strcmp(key,"JOY_AXIS_YNEG")) dir=0;
    else if (!strcmp(key,"JOY_AXIS_RXPOS")) {stick=1;dir=2;}
    else if (!strcmp(key,"JOY_AXIS_RXNEG")) {stick=1;dir=6;}
    else if (!strcmp(key,"JOY_AXIS_RYPOS")) {stick=1;dir=4;}
    else if (!strcmp(key,"JOY_AXIS_RYNEG")) {stick=1;dir=0;}
    else if (!strncmp(key,"SS_PAD_POV_",11) && key[11]>='0' && key[11]<='7' && !key[12]) {stick=2;dir=(unsigned)(key[11]-'0');}
    else if (!strcmp(key,"JOY_POV_1")) return "D-pad";
    if (dir==8) return 0;
    init_names();
    return directional[language>=1 && language<=7 ? language-1 : 0][stick][dir];
}
int ss_pad_meaningful(ss_pad_source previous, ss_pad_source next)
{
    if (next.buttons & ~previous.buttons) return 1;
    const float old[] = {previous.lx,previous.ly,previous.rx,previous.ry,previous.lt,previous.rt};
    const float now[] = {next.lx,next.ly,next.rx,next.ry,next.lt,next.rt};
    for (unsigned i=0;i<6;++i)
        if ((now[i]>.3f && old[i]<=.3f) || (now[i]<-.3f && old[i]>=-.3f)) return 1;
    return 0;
}
void ss_pad_source_set(unsigned source, unsigned slot)
{
    if (source>SS_PROMPT_PAD || slot>2) return;
    __atomic_store_n(&prompt_slot,slot,__ATOMIC_RELAXED);
    __atomic_store_n(&prompt_source,source,__ATOMIC_RELEASE);
}
unsigned ss_pad_source_get(void) { return __atomic_load_n(&prompt_source,__ATOMIC_ACQUIRE); }
unsigned ss_pad_source_slot(void) { return __atomic_load_n(&prompt_slot,__ATOMIC_RELAXED); }
void ss_pad_connected(unsigned slot, int connected)
{
    if (slot<1 || slot>2) return;
    unsigned mask=1u<<slot;
    if (connected) __atomic_fetch_or(&connected_mask,mask,__ATOMIC_RELAXED);
    else {
        __atomic_fetch_and(&connected_mask,~mask,__ATOMIC_RELAXED);
        if (ss_pad_source_get()==SS_PROMPT_PAD && ss_pad_source_slot()==slot)
            ss_pad_source_set(SS_PROMPT_TOUCH,0);
    }
}
int ss_pad_present(void) { return __atomic_load_n(&connected_mask,__ATOMIC_RELAXED)!=0; }
