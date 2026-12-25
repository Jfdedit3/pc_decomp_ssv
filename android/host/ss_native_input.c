/* Native form of 0x00410810, the button timers of the input manager: for every device and each of the 68 buttons it asks a
 * virtual function for the state (0 up, 1 pressed, 2 released, 3 held) and keeps a repeat timer. The original turns the
 * same tick time into seconds for each button and looks each button up in a list of up to 69 entries, first match wins:
 * here the time is taken once and the list is read once per device. The state functions are 0x0040ED50 (keyboard, done
 * here) and 0x0040E4A0 (the other devices, called for the buttons that their list holds). */
#define RECOMP_GENERATED_CODE
#include "host.h"
#include "splitsecond/functions.h"
#include <stdlib.h>
#include <string.h>

extern int ss_native_kernel_mode(void);
extern void ss_native_kernel_verified(unsigned kernel, uint32_t va, int equal);

#define HOST(va) ((uint8_t *)(uintptr_t)&MEM8(va))
#define BUTTONS 0x45u
#define ENTRY 0x14u                                 /* { button, code, 3 words } */
#define DEVICE 0x584u                               /* 69 entries, then { type, port, in use } at 0x564 */
#define PAD_LIST 0x00CFA780u                        /* ends with button 0x45 */

/* thiscall with up to two arguments */
static uint32_t call(void (*function)(void), uint32_t self, uint32_t frame, uint32_t a, uint32_t b, int two) {
    struct recomp_cpu *cpu = void_cpu();
    if (two) MEM32(frame -= 4) = b;
    MEM32(frame -= 4) = a;
    MEM32(frame -= 4) = RECOMP_RETADDR;
    cpu->c_ecx = self; cpu->c_esp = frame;
    function();
    return cpu->c_eax;
}

/* an unsigned 64-bit count as the original's two FILDs make it */
static double count64(uint32_t low, uint32_t high) {
    double d = (double)(int64_t)((uint64_t)(high & 0x7FFFFFFFu) << 32 | low);
    return high >> 31 ? d + 9223372036854775808.0 : d;
}

static int key_down(uint32_t self, uint32_t bank, uint32_t code) {
    return MEM8(self + 0xE515 + bank) && (MEM8(self + 0xE517 + (bank << 8) + code) & 0x80);
}

/* first[button] = the address of its first entry, 0 without one */
static void index_buttons(uint32_t list, uint32_t limit, uint32_t first[BUTTONS]) {
    memset(first, 0, BUTTONS * sizeof *first);
    for (uint32_t n = 0; n < limit; ++n, list += ENTRY) {
        uint32_t button = MEM32(list);
        if (button < BUTTONS) { if (!first[button]) first[button] = list; }
        else if (limit != BUTTONS && button == BUTTONS) return;
    }
}

static void buttons(uint32_t self, uint32_t sp) {
    uint32_t frame = ((sp - 4) & ~7u) - 0x38u, query = frame + 0x30, first[BUTTONS]; /* the original's frame */
    uint32_t clock = MEM32(0x00D57DB4u);
    MEM32(self + 0xCF64) = 0; MEM32(self + 0xCF60) = 3; MEM32(self + 0xCF5C) = 0;
    call(sub_004D5FC0, MEM32(0x00D584A8u), frame, 0, 0, 0);
    if ((int32_t)MEM32(self + 0xCF6C) <= 0) return;
    float step = (float)((double)(float)count64(MEM32(self + 0x40), MEM32(self + 0x44)) / count64(MEM32(clock + 8), MEM32(clock + 12)));
    for (int32_t i = 0; i < (int32_t)MEM32(self + 0xCF6C); ++i) {
        uint32_t devices = MEM32(self + 0xCF70), who = devices + (uint32_t)i * DEVICE + 0x564, type = MEM32(who), port = MEM32(who + 4);
        uint32_t timer = ((type << 4) + port) * 0x33Cu + self + 0x58, known = 1;
        if (type == 1) { /* the first device in use with this type and port has the list */
            uint32_t n = 0, count = MEM32(self + 0xCF6C), at = devices;
            while (n < count && !(MEM8(at + 0x56C) && MEM32(at + 0x564) == type && MEM32(at + 0x568) == port)) { ++n; at += DEVICE; }
            known = n < count && at;
            if (known) index_buttons(at, BUTTONS, first);
        } else index_buttons(PAD_LIST, 0xFFFFFFFFu, first);
        if (known) MEMF(self + 8) = 0.5f; /* every state function sets the threshold */
        for (uint32_t button = 1; button < BUTTONS; ++button, timer += 12) {
            uint32_t entry = known ? first[button] : 0, state = 0;
            if (entry && type == 1) {
                state = (key_down(self, MEM32(self + 0xE774), MEM32(entry + 4)) ? 2 : 0) + (key_down(self, MEM32(self + 0xE770), MEM32(entry + 4)) ? 1 : 0);
                if (state == 1) memcpy(HOST(self + 0xCF5C), HOST(entry + 8), 12); /* the last button pressed */
            } else if (entry) {
                MEM32(query) = button; MEM32(query + 4) = 0;
                state = call(sub_0040E4A0, self, frame, who, query, 1);
            }
            MEM8(timer + 4) = 0;
            if (state != 1 && state != 3) MEM32(timer - 4) = 0;
            else {
                if (state == 1) MEM32(timer - 4) = 0;
                if (type != 1 || !port) {
                    call(sub_00532990, MEM32(MEM32(0x00D584B0u) + 0x14), frame, type, port, 1);
                    call(sub_004D5FC0, MEM32(0x00D584A8u), frame, who, 0, 0);
                }
                uint32_t phase = MEM32(timer - 4);
                float held = MEMF(timer), rest = 0.0f;
                int fire = phase == 0;
                if (phase == 0) MEM32(timer - 4) = 1;
                else if (phase == 1 && held >= MEMF(self + 0xCF48)) { fire = 1; MEM32(timer - 4) = 2; }
                else if (phase == 2 && held >= MEMF(self + 0xCF4C)) { fire = 1; rest = held - MEMF(self + 0xCF4C); }
                if (fire) { MEMF(timer) = rest; MEM8(timer + 4) = 1; }
            }
            MEMF(timer) = MEMF(timer) + step;
        }
    }
}

/* native-lib-verify=1: the native result is taken back, the lifted one stays */
#define SELF_BYTES 0xCF74u
static __attribute__((noinline, cold)) void verify(void (*lifted)(void), uint32_t self, uint32_t sp) {
    uint32_t log = MEM32(0x00D584A8u) + 0x4C, last = MEM32(MEM32(MEM32(0x00D584B0u) + 0x14) + 4);
    uint32_t part[3] = { self, log, last }, size[3] = { SELF_BYTES, 0x24, 8 }, total = SELF_BYTES + 0x24 + 8, at = 0;
    uint8_t *was = malloc(2 * total), *own = was + total;
    struct recomp_cpu *cpu = void_cpu();
    if (!was) { lifted(); return; }
    for (int k = 0; k < 3; at += size[k++]) memcpy(was + at, HOST(part[k]), size[k]);
    buttons(self, sp);
    at = 0;
    for (int k = 0; k < 3; at += size[k++]) { memcpy(own + at, HOST(part[k]), size[k]); memcpy(HOST(part[k]), was + at, size[k]); }
    cpu->c_ecx = self; cpu->c_esp = sp;
    lifted();
    at = 0;
    int equal = cpu->c_esp == sp + 4;
    for (int k = 0; k < 3; at += size[k++]) equal &= !memcmp(own + at, HOST(part[k]), size[k]);
    ss_native_kernel_verified(10, 0x00410810u, equal);
    free(was);
}

void ss_native_buttons(void (*lifted)(void)) {
    int mode = ss_native_kernel_mode();
    struct recomp_cpu *cpu = void_cpu();
    uint32_t self = cpu->c_ecx, sp = cpu->c_esp, methods = MEM32(self);
    if (!mode || MEM32(methods + 4) != 0x0040ED50u || MEM32(methods + 8) != 0x0040E4A0u) { lifted(); return; }
    if (mode == 2) { verify(lifted, self, sp); return; }
    buttons(self, sp);
    cpu->c_esp = sp + 4;
}
