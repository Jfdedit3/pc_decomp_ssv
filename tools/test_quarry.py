"""Exercise the actual resident filter, including split reads and ZIP offsets, on the host.

Uses a small synthetic ARK. If the local PC copy is present, also checks the
three real XML members in place. No game assets are written to disk.
"""
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
from xml.etree import ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "android/host"
KEYS = (0x44C34B08, 0xB08563F8, 0x7A645756)
BONUS = {f"{kind}_{n:02}" for kind, first, last in (
    ("Musclecar", 17, 19), ("Supercar", 17, 20), ("Truck", 9, 9), ("Unique", 21, 23)
) for n in range(first, last + 1)}
START = ["Musclecar_01", "Supercar_04", "Truck_03"]

HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#define fstat _fstat64
#define stat _stat64
#define fileno _fileno
#define fseeko _fseeki64
#define ftello _ftelli64
typedef int64_t ssize_t;
#else
#include <unistd.h>
#endif
static FILE *input;
static int64_t bias;
static ssize_t test_pread(int fd, void *p, size_t n, int64_t at) {
    assert(fd == fileno(input) && at >= bias);
    if (fseeko(input, at - bias, SEEK_SET)) return -1;
    return (ssize_t)fread(p, 1, n, input);
}
#define pread test_pread
#define pthread_mutex_lock(p) ((void)0)
#define pthread_mutex_unlock(p) ((void)0)
#define void_log(s) fprintf(stderr, "%s\n", s)
static char *modes_xml;
static uint32_t modes_xml_at, modes_xml_size, modes_type_at, truck_type_at, air_type_at;
static int ss_modes_open(int fd, int64_t base, int64_t size) { return modes_xml != NULL; }
"""
DRIVER = r"""
#include "ss_quarry.inc"
int main(int argc, char **argv) {
    assert(argc == 5);
    input = fopen(argv[1], "rb");
    assert(input && !fseeko(input, 0, SEEK_END));
    int64_t size = ftello(input);
    bias = atoi(argv[2]) ? INT64_C(5368709123) : 0;
    int64_t base = bias ? bias : -1;
    int fd = fileno(input);
    if (atoi(argv[3])) {
        /* Simulate the modes overlay moving a track and adding a new one. */
        static char expanded[65537];
        modes_xml = expanded;
        modes_xml_at = (uint32_t)strtoul(argv[3], NULL, 10);
        modes_xml_size = (uint32_t)strtoul(argv[4], NULL, 10);
        modes_type_at = UINT32_MAX;
        assert(modes_xml_size < sizeof expanded);
        assert(pread(fd, expanded, modes_xml_size, bias + modes_xml_at) == modes_xml_size);
        char *p = strstr(expanded, "<!--"), *end = p ? strstr(p, "-->") : NULL;
        const char *extra = "<Track Name=\"AddedMode\"/><Track Name=\"Quarry\" SubTrack=\"A\"/>";
        assert(end && (size_t)(end + 3 - p) >= strlen(extra));
        memset(p, ' ', end + 3 - p);
        memcpy(p, extra, strlen(extra));
    }
    int flags = ss_resident_open(fd, base, size);
    assert(ss_resident_open(fd, base, size) == flags);
    printf("%d\n", flags);
    if (!(flags & RESIDENT_QUARRY_OFF)) return 0;
    for (unsigned j = 0; j < 3; ++j) {
        const quarry_xml *t = &quarry_tables[j];
        unsigned char buf[65536];
        assert(pread(fd, buf, t->size, bias + t->offset) == t->size);
        for (size_t at = 0; at < t->size; at += 23)
            ss_resident_read(flags, buf + at, t->offset + at, t->size - at < 23 ? t->size - at : 23);
        assert(!memcmp(buf, t->text, t->size));
        for (size_t i = 0; i < t->size; ++i) printf("%02x", buf[i]);
        puts("");
    }
    return 0;
}
"""


def compile_test(folder):
    modes = (HOST / "ss_modes_files.inc").read_text(encoding="utf-8")
    source = folder / "test.c"
    source.write_text(HARNESS + modes[modes.index("static void modes_span("):] + DRIVER)
    exe = folder / ("test.exe" if os.name == "nt" else "test")
    if os.name == "nt":
        command = ["cl", "/nologo", "/std:c11", "/I" + str(HOST), source]
        if not shutil.which("cl"):
            vs = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/2022/BuildTools"
            setup = vs / "VC/Auxiliary/Build/vcvars64.bat"
            command = ["cmd", "/d", "/c", "call", setup, "&&", *command]
    else:
        command = ["cc", "-std=gnu11", "-I", HOST, source, "-o", exe]
    subprocess.run(command, cwd=folder, check=True, timeout=60)
    return exe


def fixture():
    cars = "".join(f'<Car ID="{name}" Locked="false" Player="true"/>' for name in START + sorted(BONUS))
    initial = "".join(f'<Car Name="{name}"/>' for name in START + sorted(BONUS))
    tracks = '<!--' + " " * 85 + '--><Track Name="Downtown" SubTrack="A"/>'
    tracks += '<Track Name="Quarry" SubTrack="A"/>' * 5 + '<Track Name="nem_quarry" SubTrack="A"/>'
    parts = [f"<Root>{s}</Root>".encode() for s in (
        cars, f'<InitialCars>{initial}</InitialCars><UnlockableDLCCars><Car Name="Truck_07"/></UnlockableDLCCars>', tracks)]
    pos = 24 + 20 * len(parts)
    data = struct.pack("<6I", 65536, pos - 8, len(parts), 16, 0, 0)
    for key, part in zip(KEYS, parts):
        data += struct.pack("<5I", 0, pos, len(part), len(part), key)
        pos += len(part)
    return data + b"".join(parts)


def verify(exe, path):
    with path.open("rb") as f:
        _, _, count, _, _, _ = struct.unpack("<6I", f.read(24))
        index = {k: (pos, n) for _, pos, n, _, k in struct.iter_unpack("<5I", f.read(count * 20))}
        orig = []
        for key in KEYS:
            pos, n = index[key]
            f.seek(pos)
            orig.append(f.read(n))
    for enabled, zip_input, modes in ((1, 0, 0), (0, 0, 0), (0, 1, 0), (0, 1, 1), (1, 1, 1)):
        at, n = index[KEYS[2]]
        result = subprocess.check_output([exe, path, str(zip_input), str(at * modes), str(n)],
            env=dict(os.environ, SS_QUARRY_ENABLED=str(enabled)), timeout=20).splitlines()
        assert int(result[0]) == modes + 2 * (1 - enabled)
        if enabled:
            continue
        xml = [bytes.fromhex(line.decode()) for line in result[1:]]
        assert list(map(len, xml)) == list(map(len, orig))
        cars, career, playlist = map(ET.fromstring, xml)
        original = ET.fromstring(orig[0])
        assert len(cars) == len(original)
        for before, after in zip(original, cars):
            expected = dict(before.attrib)
            if before.get("ID") in BONUS:
                expected.update(Player="false", Locked="true")
            assert expected == after.attrib
        assert [x.get("Name") for x in career.find("InitialCars")] == START
        assert xml[1].split(b"</InitialCars>")[1] == orig[1].split(b"</InitialCars>")[1]
        routes = [x.get("Name") for x in playlist.iter("Track")]
        assert not {"Quarry", "nem_quarry"}.intersection(routes)
        assert ("AddedMode" in routes) == bool(modes) and "Downtown" in routes
    print("PASS", path.name, "default/disabled, ZIP, modes, partial reads, unchanged IDs, progress rules")


def main():
    sys.path.insert(0, str(ROOT / "android/launcher/tools"))
    import launcher
    spec = json.loads((ROOT / "android/port.json").read_text(encoding="utf-8"))
    launcher.validate(spec)
    option, = [o for o in spec["options"] if o["key"] == "quarry_enabled"]
    assert option["default"] == "1" and option["type"] == "bool" and not option["live"]
    assert option["section"] == "game" and option.get("launcher", True)
    activity = (ROOT / "android/app/src/org/splitsecond/port/GameActivity.java").read_text(encoding="utf-8")
    assert '"SS_QUARRY_ENABLED", "0".equals(launch.option("quarry_enabled")) ? "0" : "1"' in activity
    with tempfile.TemporaryDirectory(prefix="quarry-test-") as work:
        folder = Path(work)
        exe = compile_test(folder)
        sample = folder / "synthetic.ark"
        sample.write_bytes(fixture())
        verify(exe, sample)
        for bad in (fixture()[:60], fixture().replace(b"Unique_23", b"Missing23", 1)):
            sample.write_bytes(bad)
            output = subprocess.check_output([exe, sample, "0", "0", "0"], env=dict(os.environ, SS_QUARRY_ENABLED="0"))
            assert output.strip() == b"0"
        real = ROOT / "original/game-from-103/data/resident.ark"
        if real.is_file():
            verify(exe, real)
        else:
            print("SKIP local resident.ark unavailable")


if __name__ == "__main__":
    main()
