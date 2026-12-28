#include "host.h"
#include "ss_online.h"
#include <stdatomic.h>
#include <string.h>

/* QA overrides leave guest params untouched. LAN changes take effect at the
 * next consumer, including a race tick between two Presents. */
static atomic_int speed_percent = 100;
static atomic_int rival_power;
static atomic_int unlock_content;
static _Thread_local unsigned progress_depth;
extern int void_net_session_active(void);

static uint32_t guest_word(uint32_t address)
{
    return address && address < GUEST_USER_TOP - 4 && void_vm_readable(address, 4) ? MEM32(address) : 0;
}

int ss_port_cheats_lan(void)
{
    if (void_net_session_active() || ss_online_active()) return 1;
    /* 872C12 publishes cNetworkManager; A2AAC0 selects modes 2..6,
     * including LAN search, hosting and the transitions back to idle (1). */
    uint32_t manager = guest_word(0xD584B8u);
    if (guest_word(manager) != 0xC2BF00u) return 0;
    uint32_t mode = manager < GUEST_USER_TOP - 12 ? guest_word(manager + 8) : 0;
    return mode >= 2 && mode <= 6;
}

#ifdef __ANDROID__
#include <jni.h>
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_DrivingControls_nativeLanSession(JNIEnv *env, jclass type)
{
    (void)env;
    (void)type;
    return (jboolean)ss_port_cheats_lan();
}
#endif

void ss_port_progress_begin(void) { ++progress_depth; }
void ss_port_progress_end(void) { if (progress_depth) --progress_depth; }

void ss_port_cheats_set(int power, int speed, int rivals, int unlock)
{
    if (speed != 25 && speed != 50 && speed != 100 && speed != 160) speed = 100;
    atomic_store(&speed_percent, speed);
    atomic_store(&rival_power, !!rivals);
    atomic_store(&unlock_content, !!unlock);
    port_power_cheat_set_enabled(power);
}

uint32_t ss_port_qa_value(int key)
{
    int lan = ss_port_cheats_lan();
    int speed = lan ? 100 : atomic_load(&speed_percent);
    if (key == 0) return 0;
    if (key == 6) return !lan && !progress_depth && atomic_load(&unlock_content);
    extern float ss_fps_step_scale(void);
    float scale = speed / 100.0f * (lan ? 1.0f : ss_fps_step_scale());
    if (key == 1) return scale < 1.0f;
    if (key == 2) return scale > 1.0f;
    if (key == 5) return !lan && atomic_load(&rival_power);
    uint32_t bits;
    memcpy(&bits, &scale, sizeof bits);
    return bits;
}
