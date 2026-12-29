"""Build the solo Deadline overlay from local LIVE packs.

python -I tools/build_deadline.py XBOX_ROOT OUTPUT
No package filenames become filesystem paths. Only the two required members
of each pack are read, in memory. Supports the supplied contiguous LIVE layout.
"""
import argparse
import hashlib
import math
from pathlib import Path
import re
import struct
import xml.etree.ElementTree as ET
import zlib


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_at(stream, offset, size):
    stream.seek(offset)
    data = stream.read(size)
    require(len(data) == size, "short input")
    return data


def read_members(path, wanted):
    with path.open("rb") as stream:
        header = read_at(stream, 0, 0x400)
        require(header[:4] == b"LIVE" and header[0x360:0x364].hex() == "425607e7", "unexpected pack")

        def block(i):
            require(0 <= i < 170**3, "unsupported block")
            n = 12 + i + i // 170 + (i >= 170) + i // 28900 + (i >= 28900)
            data = read_at(stream, 4096 * n, 4096)
            digest = read_at(stream, 4096 * (n - i % 170 - 1) + 24 * (i % 170), 20)
            require(hashlib.sha1(data).digest() == digest, "damaged pack block")
            return data

        table = b"".join(block(i) for i in range(header[0x37c]))
        directories = {65535: ""}
        files = {}
        for j in range(0, len(table), 64):
            row = table[j:j+64]
            if not row[0]:
                break
            length = row[40] & 63
            require(0 < length <= 40, "invalid name length")
            name = row[:length].decode("ascii").lower()
            require("/" not in name and "\\" not in name, "invalid member name")
            key = directories[int.from_bytes(row[50:52], "big")] + name
            if row[40] & 128:
                require(len(key) < 512, "nested directory")
                directories[j//64] = key + "/"
            elif key in wanted:
                size = int.from_bytes(row[52:56], "big")
                require(key not in files and row[40] & 64 and 0 < size <= wanted[key], "unsupported member")
                first = int.from_bytes(row[47:50], "little")
                files[key] = b"".join(block(first + i) for i in range((size+4095)//4096))[:size]
        require(files.keys() == wanted.keys(), "missing DLC files")
        return files


def pack_members(path):
    files = read_members(path, {"resident_dlc.ark": 16 << 20, "ui/logic/trackfiltration.xml": 65536})
    return files["resident_dlc.ark"], files["ui/logic/trackfiltration.xml"]


def ark_key(name):
    value = 0
    for byte in name.lower().encode("ascii"):
        value = (31 * value + byte) & 0xffffffff
    return value


def index(header, endian):
    count, = struct.unpack_from(endian+"I", header, 8)
    require(0 < count <= 20000, "invalid ARK count")
    result = {}
    for i in range(count):
        flag, start, size, raw, key = struct.unpack_from(endian+"5I", header, 24 + 20*i)
        require(key not in result, "duplicate ARK key")
        result[key] = (flag, start, size, raw)
    return result


def xml(data):
    require(b"<!" not in re.sub(rb"<!--.*?-->", b"", data, flags=re.S), "unexpected XML declaration")
    return ET.fromstring(data.decode("ascii"))


def pickup_table(ark, member):
    flag, start, size, raw = member
    require(flag == 0 and size == raw <= 65536 and start + size <= len(ark), "unsupported pickups")
    points = []
    for pickup in xml(ark[start:start+size]).findall("Pickup"):
        require(pickup.get("pickup_colour") == "green", "unknown pickup type")
        row = pickup.find("transform/Row3")
        position = [float(row.attrib[k]) for k in "XYZ"]
        require(all(math.isfinite(x) and abs(x) < 100000 for x in position), "invalid pickup position")
        points.append(struct.pack("<3f", *position))
    require(0 < len(points) <= 64, "unsupported pickup count")
    return struct.pack("<I", len(points)) + b"".join(points).ljust(64*12, b"\0")


def routes(root):
    folder = root / "425607E7" / "00000002"
    result = {}
    for prefix in ("B7F7", "9EC4"):
        pack, = folder.glob(prefix+"*")
        ark, playlist = pack_members(pack)
        members = index(ark, ">")
        for track in xml(playlist).findall("./GameModes/GameMode[@Name='TimeTrialPlus']/Tracks/Track"):
            name, sub = track.attrib["Name"], track.attrib["SubTrack"]
            key = ark_key(f"GameLogic/Tracks/{name}/Params/RaceSetupOverlay_{sub}_TimeTrialPlus.params")
            flag, start, size, raw = members[key]
            require(flag == 0 and size == raw <= 131072 and start+size <= len(ark), "unsupported overlay")
            seconds, = re.findall(rb"\bTimeTrialPlusCountdown\s*=\s*(\d{1,3})\.0+\s*\(", ark[start:start+size])
            route = (name.lower(), sub.upper())
            require(0 < int(seconds) <= 120 and route not in result, "bad countdown or duplicate route")
            pk = ark_key(f"Environments/Levels/{name}/Subtracks/{sub}/Pickups/{name}.pkps")
            points = pickup_table(ark, members[pk])
            result[route] = (int(seconds), points)
            print(f"{key:08x} {name}/{sub} {int(seconds)} s {pk:08x} {points[0]} pickups")
    require(len(result) == 12, "incomplete packs")
    return result


def survival_routes(root):
    pack, = (root / "425607E7" / "00000002").glob("6615*")
    _, playlist = pack_members(pack)
    modes = xml(playlist)
    require(modes.find("./PlayModes/PlayMode[@Name='SplitScreen']/PlayableGameMode[@Name='NemesisRace']")
            is not None, "no split-screen survival race")
    tracks = modes.findall("./GameModes/GameMode[@Name='NemesisRace']/Tracks/Track")
    keys = [ark_key(t.attrib["Name"] + "/" + t.attrib["SubTrack"]) for t in tracks]
    require(len(keys) == len(set(keys)) == 5, "unexpected truck courses")
    return struct.pack("<5I", *keys)


def onslaught_routes(root):
    pack, = (root / "425607E7" / "00000002").glob("9EC4*")
    _, playlist = pack_members(pack)
    modes = xml(playlist)
    for play in ("SinglePlayer", "SplitScreen"):
        require(modes.find(f"./PlayModes/PlayMode[@Name='{play}']/PlayableGameMode[@Name='KingOfTheAir']")
                is not None, "no local Onslaught playlist")
    tracks = modes.findall("./GameModes/GameMode[@Name='KingOfTheAir']/Tracks/Track")
    keys = [ark_key(t.attrib["Name"] + "/" + t.attrib["SubTrack"]) for t in tracks]
    require(len(keys) == len(set(keys)) == 9, "unexpected Onslaught courses")
    return struct.pack("<9I", *keys)


def convert(root, survival=False, all_modes=False):
    # No PC assets or offsets. The host intersects these keys with the
    # installed TimeTrial playlist and reads bonus values from the local rules.
    table = bytearray()
    for (name, sub), (seconds, points) in routes(root).items():
        table.extend(struct.pack("<II", ark_key(name + "/" + sub), seconds))
        table.extend(points)
    if survival or all_modes:
        table.extend(survival_routes(root))
    if all_modes:
        table.extend(onslaught_routes(root))
    magic = b"SSDL0005" if all_modes else b"SSDL0004" if survival else b"SSDL0003"
    return magic + struct.pack("<I", zlib.crc32(table)) + table


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("xbox", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--survival-test", action="store_true",
                        help="include experimental split-screen Survival Race route keys")
    parser.add_argument("--all-modes", action="store_true", help="include both local multiplayer mode route sets")
    args = parser.parse_args()
    payload = convert(args.xbox, args.survival_test, args.all_modes)
    with args.output.open("xb") as output:
        output.write(payload)
