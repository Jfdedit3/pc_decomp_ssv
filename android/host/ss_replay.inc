/* The camera owns the lifetime of an Instant Replay offer. Keep the UI's
 * request attached to that offer, never to a future wreck or a menu key. */
extern float ss_view_wider(void);
extern int void_net_session_active(void);
extern int ss_online_active(void);

static uint32_t replay_token, replay_sequence, replay_camera, replay_output, replay_world;
static uint64_t replay_request_ns;

static int replay_waiting(uint32_t camera)
{
    return camera && void_vm_readable(camera, 0x2c) && !MEM8(camera + 0x18) && !MEM8(camera + 0x24);
}

/* 004C3580 publishes 82/83. 00559368 selects the camera icon and 00570500
 * shows it only when both visibility flags are set. A wreck can temporarily
 * hand the car to the AI. That does not make the camera prompt inactive. */
static int replay_visible(uint32_t world)
{
    if (!world || world != replay_world || !replay_output || u32(world + 0x30) != replay_output ||
        !replay_waiting(replay_camera)) return 0;
    uint32_t session = u32(world + 0x14), logic = u32(world + 0xe4), overlay = u32(0xd5a170);
    /* A LAN session can have one local player and no recent peer traffic. */
    uint32_t kind = u32(session);
    if (!session || kind == 6 || kind == 7 || u32(session + 0x9c) != 1 || !logic || u32(logic) != 0xba9a8c ||
        !overlay || !void_vm_readable(overlay + 8, 4) || u32(overlay + 8) > 1 ||
        void_net_session_active() || ss_online_active()) return 0;
    uint32_t phase = u32(logic + 0x10);
    if (phase >= 11 || u32(u32(logic + 0x24 + 4 * phase)) != 0xbaa08c) return 0;
    uint32_t renderer = u32(0xd5a1c4), hud = renderer ? u32(renderer + 0x2c) : 0;
    if (!hud || !void_vm_readable(hud, 0x289) || !MEM8(hud + 4) || !MEM8(hud + 0x288)) return 0;
    uint32_t block = u32(hud + 0x134);
    if (u32(block) != 0xbd1d3c) return 0;
    uint32_t icon = u32(block + 0x24);
    return u32(icon) == 0xbd2818 && void_vm_readable(icon + 8, 2) && MEM8(icon + 8) && MEM8(icon + 9);
}

/* Called under the race snapshot lock. A nonzero serial fits exactly in a jfloat. */
static void replay_publish(uint32_t world, int racing, float rect[4])
{
    /* A9A486 and A9A4B0 clear these outputs before every camera call. Only
     * inspect them after the update, when the result reaches the display. */
    if (!racing || !replay_visible(world) || !void_vm_readable(replay_output, 0x57f) ||
        !MEM8(replay_output + 0x57c) || MEM8(replay_output + 0x57e)) {
        replay_token = 0;
        replay_request_ns = 0;
        return;
    }
    if (!replay_token) {
        replay_sequence = replay_sequence % 0xffffffu + 1;
        replay_token = replay_sequence;
    }
    /* mc_replayIcon.mc_replayiconAll.mc_replayIcon on the 1280x720 HUD
     * spans x=474..814, y=69..153. Invert the centred ss_flash_frame stretch. */
    float wider = ss_view_wider();
    rect[0] = .5f + 4.f / (1280.f * wider);
    rect[1] = 111.f / 720.f;
    rect[2] = 170.f / (1280.f * wider);
    rect[3] = 42.f / 720.f;
}

static void replay_tap(uint32_t token)
{
    if (!token) replay_request_ns = 0;
    else if (token == replay_token && !replay_request_ns) replay_request_ns = void_monotonic_ns();
}

/* ABB521 requires a held action 33. A tap can fit between polls. Supply its
 * boolean at the same camera input as 004C120A for one update, so AB2D4D
 * still chooses the shot, starts playback and handles a missing recording. */
void ss_replay_camera(void (*lifted)(void))
{
    uint32_t camera = g_ecx, input = ARG(0), output = ARG(1), world = u32(0xd5a1c8);
    int inject = 0;
    pthread_mutex_lock(&lock);
    /* AB2F5F resets elapsed time on a new offer, even at the same address. */
    if (world != replay_world || camera != replay_camera || output != replay_output || !u32(camera + 0x28)) {
        replay_world = world;
        replay_camera = camera;
        replay_output = output;
        replay_token = 0;
        replay_request_ns = 0;
    }
    if (replay_request_ns) {
        inject = void_monotonic_ns() - replay_request_ns <= 250000000ull && replay_visible(world) &&
            input && void_vm_writable(input, 0x26b) && !MEM8(input + 0x26a);
        replay_request_ns = 0;
    }
    pthread_mutex_unlock(&lock);
    if (inject) MEM8(input + 0x26a) = 1;
    lifted();
    if (inject) {
        MEM8(input + 0x26a) = 0;
        void_log("[replay] HUD tap delivered to race camera");
    }
    if (!replay_waiting(camera) || !output || !void_vm_readable(output, 0x57f) ||
        !MEM8(output + 0x57c) || MEM8(output + 0x57e)) {
        pthread_mutex_lock(&lock);
        replay_token = 0;
        replay_request_ns = 0;
        pthread_mutex_unlock(&lock);
    }
}
