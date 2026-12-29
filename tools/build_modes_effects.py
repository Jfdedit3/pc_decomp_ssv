"""Convert the missing effects in the supplied Xbox packs, without game execution.

python -I tools/build_modes_effects.py XBOX_ROOT NEW_OUTPUT_DIRECTORY FFMPEG_EXE
Only fixed, reviewed effect names go to disk. Never run tools from the input.
"""
import argparse
from pathlib import Path
import struct
import subprocess
import sys
import wave

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_deadline import read_members, require


# FSB4 sample names absent from the PC effects archives. Keep the two
# incomplete banks as individual WAVs until the PC events can be remapped.
BANKS = {
    "B7F7": ("menu/dlcmenu", ("1", "2", "3", "4", "5", "pickup_drift6", "pickup_normal2")),
    "9EC4": ("locales/dlc3_nem/dlc3_nem_helicopter", ("3wavesleft", "kingoftheair_intro")),
    "6615": ("locales/dlc3_nem/dlc3_nem_truck", ("nemesisrace_intro", "blue barrel 8", "blue barrel 9")),
}


def decode(exe, payload, frames, rate, channels):
    # XMA2WAVEFORMATEX, one stream. Feed only the bounded sample to FFmpeg.
    block = 65536
    blocks = (len(payload) + block - 1) // block
    fmt = struct.pack("<HHIIHHHHIIIIIIIBBH", 0x166, channels, rate, round(len(payload)*rate/frames),
                      2*channels, 16, 34, 1, 3 if channels == 2 else 4, frames, block, 0,
                      frames, 0, 0, 0, 4, blocks)
    body = b"WAVEfmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(payload)) + payload
    data = b"RIFF" + struct.pack("<I", len(body)) + body
    result = subprocess.run([exe, "-hide_banner", "-v", "error", "-xerror", "-protocol_whitelist",
                             "pipe", "-threads", "1", "-f", "wav", "-i", "pipe:0",
                             "-f", "s16le", "pipe:1"], input=data, stdout=subprocess.PIPE,
                            check=True, timeout=30)
    require(len(result.stdout) == frames*channels*2, "unexpected decoded length")
    return result.stdout


def samples(bank, wanted, exe):
    require(bank[:4] == b"FSB4", "unknown bank")
    count, headers, size = struct.unpack_from("<III", bank, 4)
    offset = 48 + headers
    require(0 < count <= 64 and offset + size == len(bank), "invalid bank size")
    pos = 48
    found = {}
    for _ in range(count):
        length, raw, frames, size = struct.unpack_from("<H30sII", bank, pos)
        name = raw.split(b"\0")[0].decode("ascii").lower()
        require(length >= 80 and pos + length <= 48 + headers and offset + size <= len(bank), "bad entry")
        for key in wanted:
            if name != key + ".wav":
                continue
            flags, rate = struct.unpack_from("<II", bank, pos + 48)
            channels, = struct.unpack_from("<H", bank, pos + 62)
            require(key not in found and (channels, flags) in ((1, 0x1002020), (2, 0x1002040))
                    and rate == 44100 and 0 < frames <= 16*rate and size and size % 2048 == 0,
                    "unexpected XMA format")
            pcm = decode(exe, bank[offset:offset+size], frames, rate, channels)
            found[key] = (bank[pos:pos+80], pcm, channels)
            print(key, frames, channels, len(pcm))
        offset += size
        pos += length
    require(found.keys() == set(wanted), "missing effect")
    return found


def menu_bank(source, effects):
    # Preserve the event bank's sample order. Replace XMA extensions with
    # ordinary 80-byte FSB4 sample headers, signed little-endian PCM16.
    header = bytearray(source[:48])
    require(len(effects) == struct.unpack_from("<I", header, 4)[0], "incomplete menu")
    records, payload = bytearray(), bytearray()
    for original, pcm, _ in effects.values():
        record = bytearray(original)
        struct.pack_into("<H", record, 0, 80)
        struct.pack_into("<I", record, 36, len(pcm))
        mode, = struct.unpack_from("<I", record, 48)
        struct.pack_into("<I", record, 48, (mode & 0x60) | 0x110)
        records.extend(record)
        payload.extend(pcm)
    struct.pack_into("<II", header, 8, len(records), len(payload))
    return header + records + payload


def main(root, output, exe):
    require(exe.is_absolute() and exe.is_file() and not exe.resolve().is_relative_to(root.resolve()),
            "provide a trusted absolute FFmpeg path outside the Xbox directory")
    output.mkdir(exist_ok=False)
    for prefix, (bank, names) in BANKS.items():
        pack, = (root / "425607E7" / "00000002").glob(prefix+"*")
        stem = "audio/release/" + bank
        wanted = {stem+".fsb": 4 << 20}
        if prefix == "B7F7":
            wanted[stem+".fev"] = 65536
        members = read_members(pack, wanted)
        fsb = members[stem+".fsb"]
        effects = samples(fsb, names, exe)
        if prefix == "B7F7":
            fev = members[stem+".fev"]
            require(fev.startswith(b"FEV1\0\0=\0") and b"PickupWithDrift\0" in fev, "unsupported event bank")
            (output / "dlcmenu.fev").write_bytes(fev)
            (output / "dlcmenu.fsb").write_bytes(menu_bank(fsb, effects))
        else:
            for name in names:
                _, pcm, channels = effects[name]
                with wave.open(str(output / (name.replace(" ", "_")+".wav")), "wb") as stream:
                    stream.setparams((channels, 2, 44100, 0, "NONE", "not compressed"))
                    stream.writeframes(pcm)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("xbox", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("ffmpeg", type=Path)
    args = parser.parse_args()
    main(args.xbox, args.output, args.ffmpeg)
