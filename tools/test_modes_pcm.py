"""Desktop C regression for the PCM buffers passed to FMOD_OPENMEMORY_POINT.

Run python -B tools/test_modes_pcm.py. Add --zip PATH to also check the five
effects from a local modes ZIP. All fixtures and compiler outputs are temporary.
"""
import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zipfile

HOST = Path(__file__).resolve().parents[1] / "android/host"
MAX_FRAMES = 16 * 44100
EFFECTS = {"3wavesleft": 2, "kingoftheair_intro": 2, "nemesisrace_intro": 2,
           "blue_barrel_8": 1, "blue_barrel_9": 1}

HARNESS = r"""
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Exercise both alignments possible in memory.c. Poison the buffer so the
 * loader has to set both guards even if the allocator stops clearing it. */
enum { BASE = 0x21000000, MAX_PCM = 16 * 44100 * 4 };
static unsigned char guest[MAX_PCM + 256], original[MAX_PCM];
static uint32_t base, allocated;
static int fail, attempts;
#define GPTR(va) (guest + ((uint32_t)(va) - BASE))
static uint32_t void_galloc(uint32_t size) {
    assert(!allocated && size > 0 && size <= MAX_PCM + 128);
    ++attempts;
    if (fail) return 0;
    allocated = size;
    memset(GPTR(base), 0xA5, size);
    return base;
}
static void void_gfree(uint32_t va) {
    if (!va) return;
    assert(allocated && va == base);
    allocated = 0;
}

#include "ss_modes_pcm.h"

int main(int argc, char **argv) {
    assert(argc == 3);
    unsigned channels = (unsigned)atoi(argv[1]);
    int valid = atoi(argv[2]);
    uint32_t missing = UINT32_MAX, unused[28];
    assert(!modes_pcm_load(NULL, channels, &missing, unused) && !missing && !allocated);
    FILE *f = fopen("input.wav", "rb");
    assert(f);
    size_t bytes = 0;
    if (valid) {
        assert(!fseek(f, 44, SEEK_SET));
        bytes = fread(original, 1, sizeof original, f);
        assert(bytes && fgetc(f) == EOF && !ferror(f));
    }
    for (unsigned skew = 0; skew <= 8; skew += 8) {
        base = BASE + 32 + skew;
        for (fail = 0; fail <= valid; ++fail) {
            uint32_t storage = UINT32_MAX, info[28];
            memset(info, 0xA5, sizeof info);
            memset(guest, 0xCD, sizeof guest);
            attempts = 0;
            rewind(f);
            uint32_t pcm = modes_pcm_load(f, channels, &storage, info);
            if (!valid || fail) {
                assert(!pcm && !storage && !allocated);
                if (fail) assert(attempts);
                continue;
            }
            assert(storage == base && allocated && !(pcm & 15));
            assert(pcm >= base + 16 && (uint64_t)pcm + bytes + 16 <= base + allocated);
            assert(!memcmp(GPTR(pcm), original, bytes));
            for (unsigned i = 0; i < 16; ++i) {
                assert(!GPTR(pcm - 16)[i] && !GPTR(pcm + bytes)[i]);
                assert(GPTR(base - 16)[i] == 0xCD && GPTR(base + allocated)[i] == 0xCD);
            }
            const uint32_t expected[28] = {112, (uint32_t)bytes, 0, channels, 44100, 2};
            assert(!memcmp(info, expected, sizeof info));
            void_gfree(storage);
        }
    }
    assert(!fclose(f));
    return 0;
}
"""


def compile_test(folder):
    (folder / "test.c").write_text(HARNESS, encoding="utf-8")
    if os.name == "nt":
        cmd = ["cl", "/nologo", "/std:c11", "/D_CRT_SECURE_NO_WARNINGS", "/I" + str(HOST), "test.c"]
        if not shutil.which("cl"):
            vs = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/2022/BuildTools"
            cmd = ["cmd", "/d", "/c", "call", vs / "VC/Auxiliary/Build/vcvars64.bat", "&&", *cmd]
    else:
        cmd = ["cc", "-std=c11", "-I", HOST, "test.c", "-o", "test"]
    subprocess.run(cmd, cwd=folder, check=True, timeout=60)
    return folder / ("test.exe" if os.name == "nt" else "test")


def wav(channels, size):
    width = 2 * channels
    header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", size + 36, b"WAVE", b"fmt ", 16,
                         1, channels, 44100, 44100 * width, width, 16, b"data", size)
    return header + (bytes(range(1, 252)) * (size // 251 + 1))[:size]


def cases():
    for channels in (1, 2):
        frame = 2 * channels
        for frames in (1, 193, MAX_FRAMES):
            yield f"{channels} ch, {frames} frames", channels, True, wav(channels, frame * frames)
        yield "over limit", channels, False, wav(channels, frame * (MAX_FRAMES + 1))
        yield "empty data", channels, False, wav(channels, 0)
        yield "partial frame", channels, False, wav(channels, frame * 2 - 1)
        yield "wrong expected channels", channels, False, wav(3 - channels, 40)
    yield "incomplete stereo pair", 2, False, wav(2, 6)
    yield "unsupported channel count", 3, False, wav(3, 12)
    good = wav(2, 68)
    for cut in (0, 1, 43, 44, len(good) - 1):
        yield f"truncated at {cut}", 2, False, good[:cut]
    yield "trailing bytes", 2, False, good + b"bad"
    for offset in (0, 4, 8, 12, 16, 20, 22, 24, 28, 32, 34, 36, 40):
        bad = bytearray(good)
        bad[offset] ^= 1
        yield f"corrupt header field at {offset}", 2, False, bad
    bad = bytearray(good)
    struct.pack_into("<I", bad, 4, 4)
    struct.pack_into("<I", bad, 40, 0xffffffe0)
    yield "overflowing RIFF length", 2, False, bad


def run(archive):
    with tempfile.TemporaryDirectory(prefix="ss-modes-pcm-") as work:
        folder = Path(work)
        exe = compile_test(folder)

        def check(name, channels, valid, data):
            (folder / "input.wav").write_bytes(data)
            result = subprocess.run([exe, str(channels), str(int(valid))], cwd=folder, timeout=10)
            if result.returncode:
                raise AssertionError(f"{name}, channels={channels}, exit={result.returncode}")

        for count, case in enumerate(cases(), 1):
            check(*case)
        print(f"PASS {count} synthetic PCM cases, two alignments and allocation failure")
        if archive:
            with zipfile.ZipFile(archive) as z:
                for name, channels in EFFECTS.items():
                    item = z.getinfo(f"data/modes/audio/{name}.wav")
                    if item.file_size > 44 + MAX_FRAMES * channels * 2:
                        raise ValueError(f"Oversize WAV: {item.filename}")
                    check(name, channels, True, z.read(item))
            print(f"PASS {len(EFFECTS)} modes WAVs from {archive}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zip", type=Path)
    run(parser.parse_args().zip)
