#!/usr/bin/env python3
"""D3D9 shader-model 2/3 token census for Split/Second PC blobs.

A blob is a DWORD stream:

    version token   0xFFFE0300 vs_3_0, 0xFFFF0300 ps_3_0,
                    0xFFFE0200 / 0xFFFE0201 vs_2_0 / vs_2_x,
                    0xFFFF0200 / 0xFFFF0201 ps_2_0 / ps_2_x
    instructions until D3DSIO_END (0x0000FFFF)

SM2+ instruction token (bit 31 clear):

    bits 15:0    opcode (D3DSIO_*)
    bits 27:24   DWORD length of the whole instruction (SM2+)
    bit 28       predicated
    bits 30:16   comparison / sampler texture type / other controls

D3DSIO_COMMENT (0xFFFE) is ``(dword_count << 16) | 0xFFFE``. The following
dwords are the comment. A comment whose payload begins with ASCII ``CTAB`` is
the constant table. D3DSIO_END is the single dword 0x0000FFFF.

Parameter tokens have bit 31 set. Register number is bits 10:0 plus the
SM3 extension in bits 12:11 (D3DSP_REGNUM_MASK). Register type is
``((token >> 28) & 7) | ((token >> 8) & 0x18)``.

Sampler declarations put the texture type in the opcode token at bits 30:27
(D3DSP_TEXTURETYPE_SHIFT): 2 = 2D, 3 = cube, 4 = volume.

Vertex input declarations: the usage token follows DCL. Usage is bits 3:0,
usage index is bits 19:16 (D3DSP_DCL_USAGEINDEX).

CXF\\0 containers (resident.ark .fxc records) hold the bytecode. Per combo:
length-prefixed name, then for VS and PS a parameter list and a u32 blob size
plus the blob. RDHS records are reflection only (no bytecode). Combo names are
the game's variant key (lighting / material permutation), not a separate TOC.

``--extract DIR`` writes each unique blob as ``DIR/<sha1>.bin``.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import struct
import sys
from collections import Counter

# D3DSIO names we care about; others accumulate under their number.
# d3d9types.h D3DSHADER_INSTRUCTION_OPCODE_TYPE. 49..63 are unused;
# TEXCOORD is explicitly 64.
OP = {
    0: "nop", 1: "mov", 2: "add", 3: "sub", 4: "mad", 5: "mul",
    6: "rcp", 7: "rsq", 8: "dp3", 9: "dp4", 10: "min", 11: "max",
    12: "slt", 13: "sge", 14: "exp", 15: "log", 16: "lit", 17: "dst",
    18: "lrp", 19: "frc", 20: "m4x4", 21: "m4x3", 22: "m3x4", 23: "m3x3",
    24: "m3x2", 25: "call", 26: "callnz", 27: "loop", 28: "ret", 29: "endloop",
    30: "label", 31: "dcl", 32: "pow", 33: "crs", 34: "sgn", 35: "abs",
    36: "nrm", 37: "sincos", 38: "rep", 39: "endrep", 40: "if", 41: "ifc",
    42: "else", 43: "endif", 44: "break", 45: "breakc", 46: "mova",
    47: "defb", 48: "defi",
    64: "texcoord", 65: "texkill", 66: "tex", 67: "texbem", 68: "texbeml",
    69: "texreg2ar", 70: "texreg2gb", 71: "texm3x2pad", 72: "texm3x2tex",
    73: "texm3x3pad", 74: "texm3x3tex", 76: "texm3x3spec", 77: "texm3x3vspec",
    78: "expp", 79: "logp", 80: "cnd", 81: "def", 82: "texreg2rgb",
    83: "texdp3tex", 84: "texm3x2depth", 85: "texdp3", 86: "texm3x3",
    87: "texdepth", 88: "cmp", 89: "bem", 90: "dp2add",
    91: "dsx", 92: "dsy", 93: "texldd", 94: "setp", 95: "texldl", 96: "breakp",
}
RISKY = ("texldl", "texldd", "dsx", "dsy", "loop", "rep", "if", "ifc", "break", "breakc", "breakp", "texkill", "setp", "call", "callnz")

REG_CONST = {2, 11, 12, 13}  # CONST, CONST2, CONST3, CONST4
REG_CONSTINT = 7
REG_CONSTBOOL = 14
REG_SAMPLER = 10
REG_INPUT = 1
REG_PREDICATE = 19

USAGE = {
    0: "POSITION", 1: "BLENDWEIGHT", 2: "BLENDINDICES", 3: "NORMAL",
    4: "PSIZE", 5: "TEXCOORD", 6: "TANGENT", 7: "BINORMAL",
    8: "TESSFACTOR", 9: "POSITIONT", 10: "COLOR", 11: "FOG",
    12: "DEPTH", 13: "SAMPLE",
}

VER = {
    0xFFFE0300: "vs_3_0",
    0xFFFF0300: "ps_3_0",
    0xFFFE0200: "vs_2_0",
    0xFFFE0201: "vs_2_x",
    0xFFFF0200: "ps_2_0",
    0xFFFF0201: "ps_2_x",
    0xFFFE0101: "vs_1_1",
    0xFFFF0101: "ps_1_1",
    0xFFFF0104: "ps_1_4",
}

SAMPLER_TYPE = {2: "2d", 3: "cube", 4: "volume"}


def reg_index(token: int) -> int:
    """SM3 register number: bits 10:0 plus bits 13:11? 

    Wine ``shader_sm4`` is different. For SM1-3, wine
    ``shader_get_regnum`` is::

        (token & 0x7ff) | ((token & 0x00ff0000) ? no)

    The constant-table and most compilers never exceed 2047, and c-registers
    in SM3 are 0..255 (10 bits is enough). Bool/int are 0..15. The extension
    bits matter above r/c 2047 which SM3 does not allow (c0-c255, r0-r31).
    Bits 10:0 are the index.
    """
    return token & 0x7FF


def reg_type(token: int) -> int:
    return ((token >> 28) & 0x7) | ((token >> 8) & 0x18)


class Census:
    def __init__(self):
        self.files = 0
        self.unique = {"vs": set(), "ps": set(), "other": set()}
        self.versions = Counter()
        self.opcodes = Counter()
        self.samplers = Counter()
        self.usages = Counter()
        self.max_c = -1
        self.max_i = -1
        self.max_b = -1
        self.ctab = 0
        self.no_ctab = 0
        self.predicated_ins = 0
        self.parse_fail = 0
        self.blobs = 0
        self.combo_names = Counter()
        self.fxc_records = 0
        self.rdhs_records = 0
        self.named_hits = []

    def add_blob(self, blob: bytes, combo: str | None = None):
        if len(blob) < 4:
            self.parse_fail += 1
            return None
        ver = struct.unpack_from("<I", blob, 0)[0]
        # comment-first blobs exist (CTAB before version) — skin.ops in the ark
        # starts 00 03 FE FF which IS the version. Some D3DX blobs put a comment
        # token first. Handle a leading comment.
        start = 0
        if (ver & 0xFFFF) == 0xFFFE and ver != 0xFFFE0200 and (ver >> 16) != 0xFFFE:
            # comment token: low 16 bits 0xFFFE, length in 30:16
            pass
        kind = None
        if ver in VER:
            name = VER[ver]
            kind = "vs" if name.startswith("vs") else "ps" if name.startswith("ps") else "other"
        else:
            # search first 64 dwords for a version token (comment prefix)
            found = None
            for off in range(0, min(len(blob) // 4, 64)):
                w = struct.unpack_from("<I", blob, off * 4)[0]
                if w in VER:
                    found = off
                    ver = w
                    break
                if (w & 0xFFFF) != 0xFFFE:
                    break
                dwords = (w >> 16) & 0x7FFF
                # skip comment
                # loop continues by not using off increment of 1 only — handle below
                break
            if found is None and blob[:4] in (b"\x00\x03\xfe\xff",):
                pass
            if ver not in VER:
                self.parse_fail += 1
                return None
            name = VER[ver]
            kind = "vs" if name.startswith("vs") else "ps"
            start = found or 0
        digest = hashlib.sha1(blob).hexdigest()
        self.blobs += 1
        first = digest not in self.unique[kind] and digest not in self.unique["vs"] and digest not in self.unique["ps"]
        self.unique[kind].add(digest)
        if combo:
            self.combo_names[combo] += 1
        if first:
            self.versions[name] += 1
            self._parse(blob, start, name.startswith("vs"))
        return digest

    def _parse(self, blob: bytes, start_dword: int, is_vs: bool):
        n = len(blob) // 4
        words = struct.unpack_from(f"<{n}I", blob, 0) if n else ()
        i = start_dword
        ctab = False
        # If we started mid-stream, still walk from 0 when word 0 is a comment
        # so CTAB in front of the version is counted. Restart from 0 always;
        # version token is skipped like a 1-dword header when it matches VER.
        i = 0
        guard = 0
        while i < n and guard < n + 5:
            guard += 1
            w = words[i]
            if w in VER:
                i += 1
                continue
            if w == 0x0000FFFF:  # END
                self.opcodes["end"] += 1
                break
            if (w & 0xFFFF) == 0xFFFE:
                dwords = (w >> 16) & 0x7FFF
                payload = blob[(i + 1) * 4 : (i + 1 + dwords) * 4]
                if payload.startswith(b"CTAB"):
                    ctab = True
                self.opcodes["comment"] += 1
                i += 1 + dwords
                continue
            opcode = w & 0xFFFF
            # D3DSI_INSTLENGTH is the number of DWORDs after the opcode token.
            extra = (w >> 24) & 0xF
            length = extra + 1
            predicated = (w >> 28) & 1
            if predicated and opcode != 31:
                self.predicated_ins += 1
                self.opcodes["predicated"] += 1
            name = OP.get(opcode, f"op_{opcode:#x}")
            self.opcodes[name] += 1
            if opcode == 31 and i + 2 < n:  # DCL: opcode, usage/type, dest
                dest = words[i + length - 1]
                kind_tok = words[i + 1]
                if reg_type(dest) == REG_SAMPLER:
                    tex_type = (kind_tok >> 27) & 0xF
                    self.samplers[SAMPLER_TYPE.get(tex_type, f"t{tex_type}")] += 1
                elif is_vs:
                    u = kind_tok & 0xF
                    ui = (kind_tok >> 16) & 0xF
                    self.usages[f"{USAGE.get(u, str(u))}{ui}"] += 1
            # DEF/DEFI/DEFB carry literal dwords after the dest. Those
            # immediates are not parameter tokens (negative floats set bit 31).
            last_param = 1 if opcode in (47, 48, 81) else length - 1
            for k in range(1, last_param + 1):
                if i + k >= n:
                    break
                t = words[i + k]
                if (t & 0x80000000) == 0:
                    continue
                rt = reg_type(t)
                ri = reg_index(t)
                if rt in REG_CONST:
                    # CONST2/3/4 add 2048*N in some encoders; type distinguishes banks.
                    base = {2: 0, 11: 2048, 12: 4096, 13: 6144}[rt]
                    self.max_c = max(self.max_c, base + ri)
                elif rt == REG_CONSTINT:
                    self.max_i = max(self.max_i, ri)
                elif rt == REG_CONSTBOOL:
                    self.max_b = max(self.max_b, ri)
            i += length
        if ctab:
            self.ctab += 1
        else:
            self.no_ctab += 1


def _rstr(d: bytes, p: int):
    if p + 4 > len(d):
        raise ValueError("trunc string")
    n = struct.unpack_from("<I", d, p)[0]
    if n > 10_000 or p + 4 + n > len(d):
        raise ValueError("bad string")
    s = d[p + 4 : p + 4 + n].split(b"\0")[0].decode("latin1", "replace")
    return s, p + 4 + n + (n % 4)


def iter_cxf_blobs(d: bytes):
    if d[:4] != b"CXF\x00":
        return
    if len(d) < 16:
        return
    ver, _field8, ncombo = struct.unpack_from("<III", d, 4)
    if ncombo > 100_000:
        return
    p = 16
    for _ in range(ncombo):
        name, p = _rstr(d, p)
        for _stage in ("vs", "ps"):
            if p + 4 > len(d):
                return
            n = struct.unpack_from("<I", d, p)[0]
            p += 4
            if n > 10_000:
                return
            for _k in range(n):
                _pn, p = _rstr(d, p)
                p += 12
            if p + 4 > len(d):
                return
            sz = struct.unpack_from("<I", d, p)[0]
            p += 4
            if sz > len(d) - p:
                return
            yield name, d[p : p + sz]
            p += sz
    return ver


def load_ark_records(path: str):
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__))))
    import ark as arkmod

    return arkmod.Archive(path)


def census_ark(path: str, extract_dir: str | None, census: Census):
    ark = load_ark_records(path)
    # Known exe path keys (binary-triage section 3).
    interesting = [
        "shaders/skin.ops",
        "shaders/skin.ovs",
        "shaders/deform.ops",
        "shaders/deform.ovs",
        "global_shader_combos/global_shader_combos.fxc",
        "global_shader_combos/global_shader_combos.shaders",
        "global_shader_combos/global_light_shader_combos.fxc",
        "global_shader_combos/global_light_shader_combos.shaders",
    ]
    import ark as arkmod

    want = {arkmod.ark_hash(s): s for s in interesting}
    try:
        for rec in ark.iter_records():
            if rec.name_hash in want:
                census.named_hits.append(
                    f"{want[rec.name_hash]} idx={rec.index} off={rec.offset:#x} "
                    f"size={rec.stored_size} type={rec.kind}"
                )
            if rec.kind == "shaders":
                census.rdhs_records += 1
            if rec.kind != "fxc" and rec.kind not in ("vs_sm3", "ps_sm3"):
                continue
            data = ark.read_payload(rec)
            if rec.kind == "fxc":
                census.fxc_records += 1
                try:
                    any_blob = False
                    for combo, blob in iter_cxf_blobs(data):
                        any_blob = True
                        digest = census.add_blob(blob, combo)
                        if extract_dir and digest:
                            _write(extract_dir, digest, blob)
                    if not any_blob:
                        census.parse_fail += 1
                except ValueError:
                    census.parse_fail += 1
            else:
                digest = census.add_blob(data, None)
                if extract_dir and digest:
                    _write(extract_dir, digest, blob if False else data)
    finally:
        ark.close()


def _write(directory: str, digest: str, blob: bytes):
    os.makedirs(directory, exist_ok=True)
    path = os.path.join(directory, digest + ".bin")
    if not os.path.exists(path):
        with open(path, "wb") as f:
            f.write(blob)


def census_dir(directory: str, census: Census):
    for root, _dirs, files in os.walk(directory):
        for fn in files:
            if not fn.endswith(".bin"):
                continue
            blob = open(os.path.join(root, fn), "rb").read()
            census.files += 1
            census.add_blob(blob)


def report(census: Census) -> str:
    lines = []
    uvs = len(census.unique["vs"])
    ups = len(census.unique["ps"])
    lines.append(f"unique_vs: {uvs}")
    lines.append(f"unique_ps: {ups}")
    lines.append(f"blobs_seen: {census.blobs} parse_fail: {census.parse_fail}")
    lines.append(f"fxc_records: {census.fxc_records} rdhs_records: {census.rdhs_records}")
    lines.append("versions: " + " ".join(f"{k}={v}" for k, v in census.versions.most_common()))
    lines.append(f"ctab: {census.ctab} no_ctab: {census.no_ctab} predicated_tokens: {census.predicated_ins}")
    lines.append(
        f"max_c_reg: {census.max_c} max_i_reg: {census.max_i} max_b_reg: {census.max_b}"
    )
    lines.append("samplers: " + " ".join(f"{k}={v}" for k, v in census.samplers.most_common()))
    risky = " ".join(f"{k}={census.opcodes.get(k, 0)}" for k in RISKY)
    lines.append("risky: " + risky)
    top_ops = " ".join(f"{k}={v}" for k, v in census.opcodes.most_common(18))
    lines.append("opcodes: " + top_ops)
    lines.append("vertex_usages: " + " ".join(f"{k}={v}" for k, v in census.usages.most_common(16)))
    lines.append(f"combo_names: {len(census.combo_names)} distinct")
    for name, n in census.combo_names.most_common(12):
        lines.append(f"  combo {n}x {name[:100]}")
    lines.append("index_hits:")
    for h in census.named_hits:
        lines.append("  " + h)
    return "\n".join(lines)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="SM3 census")
    ap.add_argument("path", help="resident.ark or a directory of .bin blobs")
    ap.add_argument("--extract", default=None, help="write unique blobs by sha1")
    args = ap.parse_args(argv)
    census = Census()
    if os.path.isdir(args.path):
        census_dir(args.path, census)
    else:
        census_ark(args.path, args.extract, census)
    print(report(census))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
