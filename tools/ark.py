#!/usr/bin/env python3
"""Split/Second PC .ark reader (little-endian).

On-disk layout (checked on all 55 files under data\\):

    u32 magic          0x00010000
    u32 toc_offset     absolute offset of the 8-byte bridge before payloads
    u32 count          number of index records
    u32 index_offset   always 0x10 (records begin immediately after this header)

The research note called the index entries "32-byte records". Measured stride is
(toc_offset - 16) / count == 20 on every archive: five little-endian u32 fields.
A 32-byte grouping does not divide the index.

Each record (20 bytes):

    u32 prev_size   stored size of the previous record; 0 on record 0.
                    Equals the previous record's ``stored_size`` for every
                    later row (a backward link, not a second size).
    u32 name_hash   Java-style string hash of the archive-relative path:
                    h = 0; for each byte: if 'A'..'Z' then +32; h = h*31 + byte.
                    Case-insensitive. Unique per archive in the files surveyed.
                    Example: ``shaders/skin.ops`` -> record in resident.ark.
    u32 flags       0 on every record of every shipping ark (no per-record
                    codec bit). Reserved; not a compression selector.
    u32 offset      absolute file offset of this payload.
    u32 stored_size byte length of the payload.

Payloads are packed back-to-back. Sorted by ``offset`` they cover
[first.offset, EOF) with no gaps and no overlaps. ``first.offset == toc_offset + 8``.

Bridge at ``toc_offset`` (8 bytes), not a filename table:

    u32 tail_size   equals the last record's stored_size
    u32 checksum    opaque; not required to walk the index

The plaintext XML the triage calls a "TOC" is the first payload when that
payload begins with ``<Root``. It is a NODE_FACTORY scene graph
(``FileVersion``, ``Type``, ``NumberOfChildren``, ``Name``, ``Path``, ...),
not a list of archive members. Member identity is ``name_hash`` plus the
payload's own header.

Payload type is the leading magic when it is printable, else:

    !directory     text object (``!directory: <path>``); path used as the name
    <Root / <?xml  scene or UI xml
    CXF\\0          shader combo container (.fxc): VS/PS bytecode blobs
    RDHS           shader reflection (.shaders), paired with a CXF
    zlib 78 9c / 78 da / 78 01   whole-payload deflate (rare; seen inside
                   nested chunks more often than as a record head)

``packed`` is ``stored_size``. ``unpacked`` is ``stored_size`` unless the
payload itself is a zlib stream, in which case it is the decompressed length.
Nested zlib inside a larger chunk is not expanded by ``list`` / ``stats``.
"""

from __future__ import annotations

import argparse
import os
import struct
import sys
import zlib
from collections import Counter

MAGIC = 0x00010000
REC = struct.Struct("<5I")
HDR = struct.Struct("<4I")


class ArkError(Exception):
    pass


def ark_hash(name: str) -> int:
    h = 0
    for b in name.encode("latin1", "replace"):
        if 65 <= b <= 90:
            b += 32
        h = (h * 31 + b) & 0xFFFFFFFF
    return h


def _magic_type(head: bytes) -> str:
    if head.startswith(b"!directory") or head.startswith(b"!dir"):
        return "directory"
    if head.startswith(b"<Root") or head.startswith(b"<?xml") or head.startswith(b"<"):
        return "xml"
    if head.startswith(b"CXF\x00"):
        return "fxc"
    if head.startswith(b"RDHS"):
        return "shaders"
    if head[:2] in (b"\x78\x9c", b"\x78\xda", b"\x78\x01"):
        return "zlib"
    if head[:4] == b"\x00\x03\xfe\xff" or head[:4] == b"\xff\xfe\x03\x00":
        return "vs"
    if head[:4] == b"\x00\x03\xff\xff":
        return "ps"
    # vs_3_0 version token is FF FE 03 00 little-endian -> bytes 00 03 FE FF
    if len(head) >= 4 and head[0] == 0x00 and head[1] == 0x03 and head[2] == 0xFE and head[3] == 0xFF:
        return "vs_sm3"
    if len(head) >= 4 and head[0] == 0x00 and head[1] == 0x03 and head[2] == 0xFF and head[3] == 0xFF:
        return "ps_sm3"
    if len(head) >= 4 and all(32 <= c < 127 for c in head[:4]):
        return head[:4].decode("ascii")
    return "bin:" + head[:4].hex()


def _name_from_payload(kind: str, head: bytes, name_hash: int) -> str:
    if kind == "directory":
        line = head.split(b"\n", 1)[0].decode("latin1", "replace").strip()
        if line.lower().startswith("!directory:"):
            line = line.split(":", 1)[1].strip()
        return line or f"{name_hash:08x}"
    return f"{name_hash:08x}"


class Record:
    __slots__ = ("index", "prev_size", "name_hash", "flags", "offset", "stored_size", "kind", "name", "packed", "unpacked")

    def __init__(self, index, prev_size, name_hash, flags, offset, stored_size, kind, name, packed, unpacked):
        self.index = index
        self.prev_size = prev_size
        self.name_hash = name_hash
        self.flags = flags
        self.offset = offset
        self.stored_size = stored_size
        self.kind = kind
        self.name = name
        self.packed = packed
        self.unpacked = unpacked


class Archive:
    def __init__(self, path: str):
        self.path = path
        self.fp = open(path, "rb")
        hdr = self.fp.read(16)
        if len(hdr) < 16:
            raise ArkError("short header")
        self.magic, self.toc_offset, self.count, self.index_offset = HDR.unpack(hdr)
        if self.magic != MAGIC:
            raise ArkError(f"bad magic {self.magic:#x}")
        if self.index_offset != 16:
            raise ArkError(f"index_offset {self.index_offset:#x} != 0x10")
        if self.toc_offset < 16 or (self.toc_offset - 16) != self.count * 20:
            raise ArkError(
                f"index span {self.toc_offset - 16} != count*20 ({self.count}*20)"
            )
        blob = self.fp.read(self.count * 20)
        if len(blob) != self.count * 20:
            raise ArkError("truncated index")
        self._raw = [REC.unpack_from(blob, i * 20) for i in range(self.count)]
        self.size = os.path.getsize(path)
        bridge = b""
        if self.toc_offset + 8 <= self.size:
            self.fp.seek(self.toc_offset)
            bridge = self.fp.read(8)
        self.tail_size = struct.unpack_from("<I", bridge, 0)[0] if len(bridge) >= 4 else None
        self.checksum = struct.unpack_from("<I", bridge, 4)[0] if len(bridge) >= 8 else None

    def close(self):
        self.fp.close()

    def iter_records(self, with_head: bool = True):
        prev_ok = True
        for i, (prev_size, name_hash, flags, offset, stored) in enumerate(self._raw):
            if i == 0 and prev_size != 0:
                prev_ok = False
            if i and prev_size != self._raw[i - 1][4]:
                prev_ok = False
            if offset + stored > self.size:
                raise ArkError(f"record {i} exceeds file ({offset}+{stored} > {self.size})")
            kind = "bin"
            name = f"{name_hash:08x}"
            unpacked = stored
            if with_head and stored:
                self.fp.seek(offset)
                head = self.fp.read(min(stored, 256))
                kind = _magic_type(head)
                name = _name_from_payload(kind, head, name_hash)
                if kind == "zlib":
                    self.fp.seek(offset)
                    raw = self.fp.read(stored)
                    try:
                        unpacked = len(zlib.decompress(raw))
                    except zlib.error:
                        kind = "zlib-err"
            yield Record(i, prev_size, name_hash, flags, offset, stored, kind, name, stored, unpacked)
        self.prev_link_ok = prev_ok

    def read_payload(self, rec: Record) -> bytes:
        self.fp.seek(rec.offset)
        data = self.fp.read(rec.stored_size)
        if rec.kind == "zlib":
            return zlib.decompress(data)
        return data


def cmd_list(ark: Archive, limit: int | None):
    print(
        f"# {os.path.basename(ark.path)} magic={ark.magic:#x} toc={ark.toc_offset:#x} "
        f"count={ark.count} index={ark.index_offset:#x} tail={ark.tail_size} checksum={ark.checksum:#x}"
        if ark.checksum is not None
        else ""
    )
    print("idx\tname\thash\tprev_size\tflags\toffset\tpacked\tunpacked\ttype")
    n = 0
    for rec in ark.iter_records():
        print(
            f"{rec.index}\t{rec.name}\t{rec.name_hash:08x}\t{rec.prev_size}\t{rec.flags:#x}\t"
            f"{rec.offset:#x}\t{rec.packed}\t{rec.unpacked}\t{rec.kind}"
        )
        n += 1
        if limit is not None and n >= limit:
            break


def cmd_stats(ark: Archive):
    types = Counter()
    packed = 0
    unpacked = 0
    flags_nz = 0
    zlib_n = 0
    n = 0
    first_xml = None
    for rec in ark.iter_records():
        n += 1
        types[rec.kind] += 1
        packed += rec.packed
        unpacked += rec.unpacked
        if rec.flags:
            flags_nz += 1
        if rec.kind == "zlib":
            zlib_n += 1
        if first_xml is None and rec.kind == "xml":
            first_xml = rec
    xml_note = ""
    if first_xml is not None and first_xml.stored_size < 4_000_000:
        data = ark.read_payload(first_xml)
        text = data[:400].decode("latin1", "replace")
        if "FileVersion" in text:
            i = text.find("FileVersion")
            xml_note = text[i : i + 24].split('"', 2)[-2] if '"' in text[i:] else ""
            xml_note = f" xml_fileversion={xml_note}"
    type_s = " ".join(f"{k}={v}" for k, v in types.most_common())
    link = "ok" if getattr(ark, "prev_link_ok", True) else "BROKEN"
    tail = "ok" if ark._raw and ark.tail_size == ark._raw[-1][4] else "mismatch"
    print(f"file: {ark.path}")
    print(f"size: {ark.size}")
    print(
        f"header: magic={ark.magic:#010x} toc_offset={ark.toc_offset:#x} "
        f"count={ark.count} index_offset={ark.index_offset:#x}"
    )
    print(f"records: {n} prev_link={link} bridge_tail={tail} flags_nonzero={flags_nz} zlib_payloads={zlib_n}")
    print(f"bytes: packed={packed} unpacked={unpacked}")
    print(f"types: {type_s}")
    print(f"toc_xml:{xml_note if xml_note else ' (none in first xml pass)'}")
    if n != ark.count:
        print(f"error: walked {n} != count {ark.count}")
        return 1
    return 0


def _safe(name: str) -> str:
    out = []
    for ch in name:
        if ch.isalnum() or ch in "._-":
            out.append(ch)
        else:
            out.append("_")
    s = "".join(out).strip("_")
    return s[:80] or "entry"


def cmd_extract(ark: Archive, outdir: str, filt: str | None):
    os.makedirs(outdir, exist_ok=True)
    written = 0
    for rec in ark.iter_records():
        blob_name = f"{rec.name} {rec.kind} {rec.name_hash:08x}"
        if filt and filt.lower() not in blob_name.lower():
            continue
        data = ark.read_payload(rec)
        fn = f"{rec.index:05d}_{rec.kind}_{rec.name_hash:08x}_{_safe(rec.name)}"
        path = os.path.join(outdir, fn)
        with open(path, "wb") as f:
            f.write(data)
        written += 1
    print(f"extracted {written} -> {outdir}")
    return 0


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Split/Second PC .ark tool")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p_list = sub.add_parser("list", help="list records")
    p_list.add_argument("ark")
    p_list.add_argument("--limit", type=int, default=None)
    p_ex = sub.add_parser("extract", help="extract payloads")
    p_ex.add_argument("ark")
    p_ex.add_argument("outdir")
    p_ex.add_argument("--filter", default=None, help="substring of name, type, or hash")
    p_st = sub.add_parser("stats", help="summarize an archive")
    p_st.add_argument("ark")
    args = ap.parse_args(argv)
    try:
        ark = Archive(args.ark)
    except (OSError, ArkError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    try:
        if args.cmd == "list":
            cmd_list(ark, args.limit)
            return 0
        if args.cmd == "stats":
            return cmd_stats(ark)
        if args.cmd == "extract":
            return cmd_extract(ark, args.outdir, args.filter)
    finally:
        ark.close()
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
