"""Exercise the Onslaught read overlay on synthetic and optional local PC profiles."""
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RACE = b"""/RaceSetup/Nemesis:
Selection0 = TargetLeaderHelicopter.params;
/RaceSetup/Logic/PowerBar/MissileWave:
Enabled = false;
'Missile Dodge' = 0.0 (0.0, 100.0);
'Perfect Wave Bonus' = 0.0 (0.0, 100.0);
/RaceSetup/Logic/PowerBar:
'Default Power Bar Percentage' = 0.0 (0.0, 100.0);
Enabled = false;
/RaceSetup/Logic/TriggeredPowerPlay:
Enabled = false;
"""
TARGET = b"""/GameLogic/Nemesis/TargetLeaderHelicopter/cNemesisPlayerTriggerableComponent:
HelicopterLife = 4 (0, 128);
DamageForLevelOnePowerplay = 1 (0, 128);
DamageForLevelTwoPowerplay = 4 (0, 128);
/GameLogic/Nemesis/TargetLeaderHelicopter/cNemesisThrowDebrisComponent/Release Mechanics/ReleaseMechanicMissile:
'Player Attacking Chopper Enabled' = false;
"""
HUD = b"""/RaceSetupHUD/Bumper:
'Power Bar Turned On' = false;
/RaceSetupHUD/Chase:
'Enable Waves Element' = true;
'Power Bar Turned On' = false;
/RaceSetupHUD/Other:
'Power Bar Turned On' = false;
"""

HARNESS = r"""
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif
static char *modes_xml;
static uint32_t modes_xml_size, modes_xml_at, modes_type_at, truck_type_at, air_type_at;
"""
DRIVER = r"""
int main(void) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    uint32_t n[4];
    static char race[524289], target[524289], hud[524289];
    while (fread(n, sizeof n, 1, stdin)) {
        if (!n[3] || n[0] >= sizeof race || n[1] >= sizeof target || n[2] >= sizeof hud ||
            fread(race, 1, n[0], stdin) != n[0] || fread(target, 1, n[1], stdin) != n[1] ||
            fread(hud, 1, n[2], stdin) != n[2]) return 1;
        race[n[0]] = target[n[1]] = hud[n[2]] = 0;
        unsigned accepted = modes_air_controls(race, 0x80000000u, target, 0x1234);
        putchar(accepted);
        putchar(accepted && modes_air_hud(hud, 0x900000));
        for (unsigned j = 0; j < 3; ++j) {
            char *text = j == 2 ? hud : j ? target : race;
            uint32_t at = j == 2 ? 0x900000 : j ? 0x1234 : 0x80000000u;
            for (size_t i = 0; i < n[j]; i += n[3])
                ss_modes_read(text + i, at + i, n[j] - i < n[3] ? n[j] - i : n[3]);
            fwrite(text, 1, n[j], stdout);
        }
    }
    return 0;
}
"""


def build(folder):
    source = (ROOT / "android/host/ss_modes_files.inc").read_text(encoding="utf-8")
    (folder / "test.c").write_text(HARNESS + source[source.index("static void modes_span("):] + DRIVER,
                                    encoding="utf-8")
    if os.name == "nt":
        cmd = ["cl", "/nologo", "/std:c11", "test.c"]
        if not shutil.which("cl"):
            vs = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/2022/BuildTools"
            cmd = ["cmd", "/d", "/c", "call", vs / "VC/Auxiliary/Build/vcvars64.bat", "&&", *cmd]
    else:
        cmd = ["cc", "-std=c11", "test.c", "-o", "test"]
    subprocess.run(cmd, cwd=folder, check=True, timeout=60)
    return folder / ("test.exe" if os.name == "nt" else "test")


def verify(exe, race, target, hud):
    # Each invalid profile follows a valid one in the same process, detecting
    # stale offsets. A later unrelated Enabled must not complete a partial match.
    cases = [(race, target, 1, True), (race, target.replace(b"HelicopterLife = 4", b"HelicopterLife = 8"), 7, False),
             (race, target, 23, True), (race.replace(b"PowerBar:", b"PowerBar:\n/Other:"), target, 7, False),
             (race, target, 524288, True), (race, target.replace(b"Player Attacking", b"Enemy Attacking"), 1, False)]
    cases = [(a, b, hud, step, ok, ok) for a, b, step, ok in cases]
    cases.append((race, target, hud.replace(b"/Bumper:", b"/Other:"), 3, True, False))
    data = b"".join(struct.pack("<4I", len(a), len(b), len(h), step) + a + b + h
                    for a, b, h, step, _, _ in cases)
    out = subprocess.run([exe], input=data, capture_output=True, check=True, timeout=10).stdout
    first = None
    for a, b, h, _, ok, visible in cases:
        end = 2 + len(a) + len(b)
        assert out[:2] == bytes([ok, visible])
        x, y, z, out = out[2:2 + len(a)], out[2 + len(a):end], out[end:end + len(h)], out[end + len(h):]
        expected = h
        if visible:
            for camera in (b"Chase", b"Bumper"):
                at = expected.index(b"'Power Bar Turned On' = false;", expected.index(b"/RaceSetupHUD/" + camera + b":"))
                expected = expected[:at] + expected[at:].replace(b"false;", b"true; ", 1)
        assert z == expected
        if not ok:
            assert (x, y) == (a, b)
            continue
        if first is None:
            first = x, y
        assert (x, y) == first
        bar = x.split(b"/RaceSetup/Logic/PowerBar:")[1].split(b"\n/")[0]
        wave = x.split(b"/RaceSetup/Logic/PowerBar/MissileWave:")[1].split(b"\n/")[0]
        track = x.split(b"/RaceSetup/Logic/TriggeredPowerPlay:")[1].split(b"\n/")[0]
        assert b"Enabled = true;" in bar and b"Enabled = true;" in wave and b"Enabled = false;" in track
        assert b"'Default Power Bar Percentage' = 0.0 " in bar
        assert re.search(rb"'Missile Dodge'\s*=\s*5\.0 ", wave)
        assert re.search(rb"'Perfect Wave Bonus'\s*=\s*30\.0 ", wave)
        assert b"'Player Attacking Chopper Enabled' = true;" in y
        hp = int(re.search(rb"HelicopterLife\s*=\s*(\d+)", y)[1])
        assert 4 * 20 < hp <= 128 and b"DamageForLevelTwoPowerplay = 4 " in y
    assert not out


def main():
    with tempfile.TemporaryDirectory(prefix="ss-onslaught-") as work:
        exe = build(Path(work))
        verify(exe, RACE, TARGET, HUD)
        print("PASS synthetic Onslaught, fragmented reads and incompatible profiles")
        path = ROOT / "original/game-from-103/data/resident.ark"
        if path.is_file():
            with path.open("rb") as f:
                count = struct.unpack("<6I", f.read(24))[2]
                profiles = {}
                for kind, at, n, raw, key in struct.iter_unpack("<5I", f.read(count * 20)):
                    if key in (0x2D3AAFB9, 0xDDF1EA5F, 0x64ECFE4F):
                        assert not kind and n == raw and n <= 524288
                        f.seek(at)
                        profiles[key] = f.read(n)
                verify(exe, profiles[0x2D3AAFB9], profiles[0xDDF1EA5F], profiles[0x64ECFE4F])
                print("PASS local KingOfTheAir, TargetLeaderHelicopter and HUD cameras")


if __name__ == "__main__":
    main()
