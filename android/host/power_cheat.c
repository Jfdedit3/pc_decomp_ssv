#include "host.h"
#include "ss_online.h"
#include <stdatomic.h>
#include <math.h>
#include <string.h>
#include <time.h>

static atomic_int power_cheat_enabled;
static int applied_logged;
static uint64_t diagnostic_at;

void port_power_cheat_set_enabled(int enabled)
{
    if (atomic_exchange_explicit(&power_cheat_enabled, !!enabled, memory_order_relaxed) == 0 && enabled)
        void_log("power-cheat on");
}

/* Check the base before adding offsets, including overflow and NULL. */
static int readable_field(uint32_t base, uint32_t offset, uint32_t size)
{
    return base && base < GUEST_USER_TOP && offset < GUEST_USER_TOP - base &&
        size <= GUEST_USER_TOP - base - offset &&
        void_vm_readable(base + offset, size);
}

static int read_field(uint32_t base, uint32_t offset, uint32_t *value)
{
    if (!readable_field(base, offset, 4)) return 0;
    *value = MEM32(base + offset);
    return 1;
}

/* Present holds the guest machine. Resolve afresh across race transitions.
 * 78D680 selects local slot zero's car, 4467A0 selects its logic container.
 * The actual player meter is cPowerBarOutput+8 (43D6FE, HUD 4C693B).
 * AI snapshot slot 1 has a DIFFERENT layout: charge is +C (51AD86).
 * Filling only that snapshot is overwritten from the player output (52C1BC).
 * Address/line evidence: .relay-scratch/g16/pc2/report.md. */
void port_power_cheat_present(void)
{
    extern int ss_port_cheats_lan(void);
    if (ss_port_cheats_lan() || !atomic_load_explicit(&power_cheat_enabled, memory_order_relaxed)) return;

    uint32_t session=0, world=0, world_session=0, locals=0, index=0, logic=0, count=0, array=0;
    uint32_t car=0, slot=0, component=0, component_vtable=0, vtable=0, power=0, hud_power=0, bits=0;
    const char *guard = "unknown";
#define REQUIRE(label, condition) do { if (!(condition)) { guard = label; goto rejected; } } while (0)
    /* D5A170 is the 798AE0 controller, NOT the 78D680 session layout.
     * Engine consumers select the session through current world+14. */
    REQUIRE("world", read_field(0xD64C74u, 0, &world));
    REQUIRE("world-session", read_field(world, 0x14u, &world_session) && world_session);
    session = world_session;
    REQUIRE("local-count", read_field(session, 0x9Cu, &locals) && locals && locals <= 2);
    REQUIRE("player-index", read_field(session, 0xD0u, &index));
    REQUIRE("logic", read_field(world, 0xE4u, &logic));
    REQUIRE("car-count", read_field(logic, 0x18u, &count) && index < count && index < 32);
    REQUIRE("car-array", read_field(logic, 0x1Cu, &array));
    REQUIRE("car", read_field(array, index * 4, &car));
    REQUIRE("slot-id", read_field(0xD03214u, 0, &slot) && slot < 0x1Du);
    REQUIRE("component", read_field(car, 0xA4u + slot * 4, &component));
    REQUIRE("component-vtable", read_field(component, 0, &component_vtable) && component_vtable == 0xBA865Cu);
    REQUIRE("power", read_field(component, 0x2Cu, &power));
    REQUIRE("hud-output", read_field(car, 0xCu + slot * 4, &hud_power) && hud_power == power);
    REQUIRE("power-vtable", read_field(power, 0, &vtable) && vtable == 0xBA8698u);
    REQUIRE("meter-writable", readable_field(power, 8, 4) && void_vm_writable(power + 8, 4));
    REQUIRE("maximum-read", read_field(0xBA1090u, 0, &bits));

    float maximum;
    memcpy(&maximum, &bits, sizeof maximum);
    REQUIRE("maximum-finite-positive", isfinite(maximum) && maximum > 0);

    /* 519B30 then 519BF0, on the current/output side of D64BD0.
     * Optional during construction/teardown; never interpret the input side's
     * much larger slot-1 object as an output charge object. */
    uint32_t state, cars, snapshot_car, components, snapshot = 0, car_index;
    if (read_field(0xD64BD0u, 0, &state) &&
        read_field(state, 4, &cars) &&
        read_field(cars, 4, &count) && index < count &&
        read_field(cars, 8, &array) && read_field(array, index * 4, &snapshot_car) &&
        read_field(snapshot_car, 0x10u, &car_index) && car_index == index &&
        read_field(snapshot_car, 8, &count) && (int32_t)count > 1 &&
        read_field(snapshot_car, 0xCu, &components) &&
        read_field(components, 4, &snapshot) &&
        readable_field(snapshot, 0xCu, 4) && void_vm_writable(snapshot + 0xCu, 4)) {
        MEM32(snapshot + 0xCu) = bits;
    } else {
        snapshot = 0;
    }
    MEM32(power + 8) = bits;
    if (!applied_logged) {
        applied_logged = 1;
        void_log("power-cheat first applied world=0x%08x player=%u car=0x%08x power=0x%08x meter=0x%08x snapshot=0x%08x snapshot_meter=0x%08x max=%g bits=0x%08x",
                 world, index, car, power, power + 8, snapshot, snapshot ? snapshot + 0xCu : 0, (double)maximum, bits);
    }
    return;
rejected:
    if (!applied_logged) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
        if (!diagnostic_at || now - diagnostic_at >= 5000000000ull) {
            diagnostic_at = now;
            /* Complete a read-only snapshot even after an early guard failed.
             * Each dependent address still goes through the checked reader. */
            read_field(0xD64C74u, 0, &world);
            read_field(world, 0x14u, &world_session);
            read_field(world, 0xE4u, &logic);
            read_field(logic, 0x18u, &count);
            read_field(logic, 0x1Cu, &array);
            if (index < count && index < 32) read_field(array, index * 4, &car);
            read_field(0xD03214u, 0, &slot);
            if (slot < 0x1Du) {
                read_field(car, 0xA4u + slot * 4, &component);
                read_field(car, 0xCu + slot * 4, &hud_power);
            }
            read_field(component, 0, &component_vtable);
            read_field(component, 0x2Cu, &power);
            read_field(power, 0, &vtable);
            uint32_t session_vt=0, world_vt=0, logic_vt=0, car_vt=0, controller=0;
            read_field(0xD5A170u, 0, &controller);
            read_field(session, 0, &session_vt); read_field(world, 0, &world_vt);
            read_field(logic, 0, &logic_vt); read_field(car, 0, &car_vt);
            void_log("power-cheat pending guard=%s controller=0x%08x session=0x%08x locals=%u player=%u world=0x%08x world_session=0x%08x logic=0x%08x count=%u array=0x%08x car=0x%08x slot=%u component=0x%08x power=0x%08x hud_power=0x%08x vtables=%08x,%08x,%08x,%08x,%08x,%08x max_bits=%08x",
                guard, controller, session, locals, index, world, world_session, logic, count, array, car, slot, component, power, hud_power, session_vt, world_vt, logic_vt, car_vt, component_vtable, vtable, bits);
        }
    }
#undef REQUIRE

}
