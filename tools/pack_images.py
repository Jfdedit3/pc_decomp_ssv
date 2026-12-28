"""Reduce the prepared PE images to the bytes the port can read.

The lifted code runs as ARM64 in libsplitsecond.so. Of the images (generated/input) the host still needs the headers,
the import and export tables and the data sections, plus the few places in the code sections that are read as data:

- jump tables and byte maps that the lifted `jmp [reg*4 + table]` still loads, and every other constant of the lifted
  code, the host sources or a data section that points into a code section without being a function entry;
- the DirectInput object tables, even if the lift mistook a table for a function;
- the mixed .securom section, which holds import names used before the read audit starts;
- the C++ exception handler stubs, whose instruction bytes eh.c (funcinfo) decodes to find the FuncInfo.

Everything else in the code sections, the relocation sections and the icon resources is set to zero. The file keeps its
size and layout. Deflate in the APK removes the zeros. Verify a new lift with
`build_android.py --image-audit` and `build_apk.py --full-images`. The diagnostic library records reads
from the interiors of code sections, and
`pack_images.py --audit LOG` compares that log with the kept ranges.

python tools/pack_images.py --out DIR        write the reduced images and print a table
python tools/pack_images.py --audit LOG...   check audit logs against the kept ranges
"""
import argparse
import bisect
import hashlib
import json
from pathlib import Path
import re
import struct
import zlib

ROOT = Path(__file__).resolve().parents[1]
CNT_CODE = 0x20
SMALL = 0x2000              # a code section up to this size stays whole (.ssport: this port's own stubs and table)
BEFORE, AFTER = 64, 512     # window around a data reference into a code section
RT_ICON = 3
LITERAL = re.compile(rb'0[xX]([0-9A-Fa-f]{6,8})(?=[uUlL]*\b)')
CASE = re.compile(rb'\bcase 0x[0-9A-Fa-f]+u?:|\bRECOMP_ENTER\([^)]*\)|\bL_[0-9A-F]{8}\b')
COMMENT = re.compile(rb'/\*.*?\*/|//[^\r\n]*', re.S)
MEMORY = re.compile(rb'\b(?:MEM(?:8|16|32|64)|ADDR|GPTR|read32|read8|read16|U32|U8|U16|lift32_read)\s*\(([^()]*(?:\([^()]*\)[^()]*)*)\)')
INSTRUCTION_SITE = re.compile(rb'(?:case\s+|RECOMP_ENTER\s*\(\s*)$')


class Image:
    def __init__(self, module):
        self.name, self.file = module['name'], module['file']
        self.data = (ROOT / 'generated/input' / self.file).read_bytes()
        report = json.loads((ROOT / 'generated' / self.name / 'report.json').read_text(encoding='utf-8'))
        if hashlib.sha256(self.data).hexdigest() != report['image_sha256']:
            raise SystemExit('Prepared image differs from generated code: ' + self.file)
        d = self.data
        nt, = struct.unpack_from('<I', d, 0x3C)
        count, = struct.unpack_from('<H', d, nt + 6)
        optional, = struct.unpack_from('<H', d, nt + 20)
        self.base, = struct.unpack_from('<I', d, nt + 0x34)
        self.size, = struct.unpack_from('<I', d, nt + 0x50)
        self.resources, = struct.unpack_from('<I', d, nt + 0x88)
        self.sections = []
        for i in range(count):
            o = nt + 24 + optional + 40 * i
            name = d[o:o + 8].rstrip(b'\0').decode('latin-1')
            _, va, raw_size, raw = struct.unpack_from('<IIII', d, o + 8)
            flags, = struct.unpack_from('<I', d, o + 36)
            self.sections.append((name, self.base + va, raw_size, raw, flags))
        self.code = [s for s in self.sections if s[4] & CNT_CODE and s[2] > SMALL]
        self.keep = []

    def section(self, va):
        return next((s for s in self.sections if s[1] <= va < s[1] + s[2]), None)

    def in_code(self, va):
        return any(s[1] <= va < s[1] + s[2] for s in self.code)

    def offset(self, va):
        s = self.section(va)
        return None if s is None else s[3] + va - s[1]

    def u32(self, va):
        o = self.offset(va)
        return struct.unpack_from('<I', self.data, o)[0] if o is not None and o + 4 <= len(self.data) else 0

    def bytes_at(self, va, n):
        o = self.offset(va)
        return b'' if o is None else self.data[o:o + n]


def dispatch_entries():
    text = (ROOT / 'generated/dispatch.c').read_text(encoding='utf-8')
    return {int(m, 16) for m in re.findall(r'\{0x([0-9A-F]{8})u, ', text)}


def function_sources(name):
    directory = ROOT / 'generated' / name
    if name != 'splitsecond':
        return directory.glob('functions_*.c')

    # Match the library receipt even when references() is called without load().
    from generated_roster import report_sources
    path = directory / 'report.json'
    try:
        report = json.loads(path.read_bytes())
    except (OSError, ValueError) as exc:
        raise ValueError(f'Cannot read generated report {path}: {exc}') from exc
    if not isinstance(report, dict):
        raise ValueError(f'Invalid generated report: {path}')
    return report_sources(directory, report)


def references(images, compiled_root=None, reads=None):
    """Constants of the lifted code and of the host sources that lie in a code section."""
    found = set()
    low, high = min(i.base for i in images), max(i.base + i.size for i in images)
    paths = [p for i in images for p in function_sources(i.name)]
    paths += [p for p in (ROOT / 'android/host').iterdir() if p.suffix in ('.c', '.h', '.inc') and not p.name.startswith(('cdr_vk', 'cdr_shader_library'))]
    paths += list((ROOT / 'generated').glob('*.inc'))
    paths += list((Path(compiled_root) if compiled_root is not None else ROOT / 'build/parallel-guest/patched').rglob('*.c'))
    excluded = [(va, va+size) for image in images for name, va, size, _, _ in image.code if name in ('Stext', 'Sitext')]
    for path in paths:
        code = COMMENT.sub(lambda m: b'\n'*m[0].count(b'\n'), path.read_bytes())
        functions = [(m.start(), int(m[1],16)) for m in re.finditer(rb'void (?:sub_|ss_fmod_lifted_)([0-9A-F]{8})\(void\)', code)]
        function_starts = [a for a,_ in functions]
        last_end, line_number = 0, 0
        for literal in LITERAL.finditer(code):
            if literal.start() and (code[literal.start()-1:literal.start()].isalnum() or code[literal.start()-1] in (45,95)):
                continue
            value = int(literal[1],16)
            if not low <= value < high:
                continue
            if INSTRUCTION_SITE.search(code[max(0,literal.start()-40):literal.start()]):
                continue
            found.add(value)
            if reads is not None and literal.start() >= last_end:
                start = code.rfind(b'\n', 0, literal.start()) + 1
                end = code.find(b'\n', literal.end())
                if end < 0: end = len(code)
                line_number += code.count(b'\n', last_end, end) + 1
                last_end = end + 1
                index = bisect.bisect_right(function_starts, start)-1
                function = functions[index][1] if index >= 0 else 0
                if any(a <= function < b for a,b in excluded):
                    continue
                for context in MEMORY.finditer(code[start:end]):
                    for m in LITERAL.finditer(context[1]):
                        if re.search(rb'-\s*$', context[1][:m.start()]):
                            continue
                        value = int(m[1], 16)
                        if low <= value < high:
                            reads.setdefault(value, (path, line_number))
    return found


def exception_stub(image, va):
    """eh.c funcinfo(): the ranges it reads when va is a C++ exception handler stub, else nothing."""
    code = image.bytes_at(va, 64)
    if code[:4] != b'\x8B\x54\x24\x08' and code[:1] != b'\xB8':
        return []
    for at in range(0, 48):
        if code[at:at + 1] == b'\xB8' and (code[at + 5:at + 6] == b'\xE9' or code[at + 5:at + 7] == b'\xFF\x25'):
            magic = image.u32(struct.unpack_from('<I', code, at + 1)[0])
            if 0x19930520 <= magic <= 0x19930522:
                ranges = [(va, va + 64)]
                for call in range(0, at):         # the __security_check_cookie the stub calls
                    if code[call:call + 1] == b'\xE8':
                        target = (va + call + 5 + struct.unpack_from('<i', code, call + 1)[0]) & 0xFFFFFFFF
                        if image.in_code(target):
                            ranges.append((target, target + 16))
                return ranges
        if code[:1] == b'\xB8':
            return []
    return []


def input_tables(image):
    """Keep DIDATAFORMAT.rgodf in full, as read by dinput8.c SetDataFormat.

    The EXE's 164-record array at 00771390 has a dispatch entry. Filtering
    dispatch addresses or keeping only a window loses most of the records.
    """
    for match in re.finditer(struct.pack('<II', 24, 16), image.data):
        if match.start() + 24 > len(image.data):
            continue
        count, start = struct.unpack_from('<II', image.data, match.start() + 16)
        if count and image.in_code(start):
            section = image.section(start)
            end = start + count * 16
            if end > section[1] + section[2]:
                raise ValueError(f'{image.file}: DirectInput table outside section at {start:08X}')
            yield start, end


def plan(images, compiled_root=None):
    entries = dispatch_entries()
    reads = {}
    constants = references(images, compiled_root, reads)
    for image in images:
        ranges = list(input_tables(image))
        refs = {v for v in constants if image.in_code(v) and v not in entries}
        for name, va, size, raw, flags in image.sections:
            if any(s[1] == va for s in image.code) or name == '.reloc':
                continue
            for (value,) in struct.iter_unpack('<I', image.data[raw:raw + (size & ~3)]):
                if image.in_code(value) and value not in entries:
                    refs.add(value)
        for v in refs:
            first, last = v, v + 4
            while image.in_code(image.u32(last)) and image.in_code(last):
                last += 4
            while image.in_code(image.u32(first - 4)) and image.in_code(first - 4):
                first -= 4
            ranges.append((first - BEFORE, last + AFTER))
        stubs = 0
        # Some VC8 GS handlers are not lifted function entries. Check every
        # possible start, including the inner mov eax, FuncInfo stub.
        for _, va, size, raw, _ in image.code:
            # mprotect only covers whole pages. Preserve both partial edges
            # even on a 16 KiB device, so the audit covers every removed byte.
            ranges.extend(((va, min(va + size, (va + 16383) & ~16383)),
                           (max(va, (va + size) & ~16383), va + size)))
            for m in re.finditer(rb'(?=\x8b\x54\x24\x08|\xb8....(?:\xe9|\xff\x25))',
                                 image.data[raw:raw + size], re.S):
                found = exception_stub(image, va + m.start())
                stubs += bool(found)
                ranges += found
        # bind_imports runs before the first audited load. The EXE has
        # IMAGE_IMPORT_BY_NAME records in this mixed code/data section.
        ranges.extend((va, va + size) for name, va, size, _, _ in image.code if name == '.securom')
        merged = []
        for a, b in sorted(ranges):
            if merged and a <= merged[-1][1]:
                merged[-1][1] = max(merged[-1][1], b)
            else:
                merged.append([a, b])
        image.keep, image.refs, image.stubs = merged, len(refs), stubs
    validate_reads(images, reads)


def validate_reads(images, reads):
    starts = {image: [a for a,_ in image.keep] for image in images}
    for value, (path, line) in sorted(reads.items()):
        for image in images:
            if not image.in_code(value):
                continue
            k = bisect.bisect_right(starts[image], value) - 1
            if k < 0 or value + 4 > image.keep[k][1]:
                raise ValueError(f'Image memory read {value:08X} at {path}:{line} is outside kept ranges; retain the data before packaging.')


def icons(image):
    """File ranges of the RT_ICON images. The host answers LoadIcon with a fixed handle and never reads them."""
    if not image.resources:
        return []
    root, out = image.base + image.resources, []

    def walk(offset, kind):
        named, ids = struct.unpack('<HH', image.bytes_at(root + offset + 12, 4))
        for i in range(named + ids):
            key, target = struct.unpack('<II', image.bytes_at(root + offset + 16 + 8 * i, 8))
            this = key if kind is None else kind
            if target >> 31:
                walk(target & 0x7FFFFFFF, this)
            elif this == RT_ICON:
                rva, size = struct.unpack('<II', image.bytes_at(root + target, 8))
                at = image.offset(image.base + rva)
                out.append((at, at + size))
    walk(0, None)
    return out


def for_package(data):
    """Keep dump-machine profile names out of packaged PE data, without moving any bytes."""
    def portable(match):
        name = match[1]
        if name.rstrip(b'_') in (b'Player', b'Public', b'User', b'U'):
            return match[0]
        replacement = b'Player' if len(name) >= 6 else b'User' if len(name) >= 4 else b'U'
        start, end = match.start(1) - match.start(), match.end(1) - match.start()
        return match[0][:start] + replacement.ljust(len(name), b'_') + match[0][end:]
    return re.sub(rb'[A-Za-z]:\\{1,2}Users\\{1,2}([^\\\x00]+)\\{1,2}[^\x00]*', portable, data)


def reduce(image):
    data = bytearray(image.data)
    for name, va, size, raw, flags in image.sections:
        if name == '.reloc':
            data[raw:raw + size] = bytes(size)
    for a, b in icons(image):
        data[a:b] = bytes(b - a)
    for name, va, size, raw, flags in image.code:
        out = bytearray(size)
        for a, b in image.keep:
            a, b = max(a, va), min(b, va + size)
            if a < b:
                out[a - va:b - va] = image.data[raw + a - va:raw + b - va]
        data[raw:raw + size] = out
    return for_package(bytes(data))


def load(compiled_root=None):
    included = set(re.findall(r'^\s*\{\s*"([^"]+)"', (ROOT / 'generated/modules.inc').read_text(encoding='utf-8'), re.M))
    modules = json.loads((ROOT / 'config/modules.json').read_text(encoding='utf-8'))['modules']
    images = [Image(m) for m in modules if m['file'] in included]
    if not images or {i.file for i in images} != included:
        raise ValueError("Incomplete PE module list")
    plan(images, compiled_root)
    return images


def write(folder, compiled_root=None):
    """Write the reduced images into folder; return a receipt per file."""
    receipt = {}
    for image in load(compiled_root):
        data = reduce(image)
        (Path(folder) / image.file).write_bytes(data)
        code = sum(s[2] for s in image.code)
        kept = sum(min(b, s[1] + s[2]) - max(a, s[1]) for a, b in image.keep for s in image.code if a < s[1] + s[2] and b > s[1])
        receipt[image.file] = dict(size=len(data), code_bytes=code, code_bytes_kept=kept, data_references=image.refs,
                                   exception_stubs=image.stubs, original_sha256=hashlib.sha256(image.data).hexdigest(),
                                   sha256=hashlib.sha256(data).hexdigest(),
                                   deflated_before=len(zlib.compress(image.data, 9)), deflated=len(zlib.compress(data, 9)))
    return receipt


def audit(logs):
    """Audit lines: `[image-audit] read VA+SIZE`. Every one in a code section must lie in a kept range."""
    images = load()
    reads, missed, opened = 0, [], []
    for log in logs:
        text = log.read_text(encoding="utf-8", errors="replace")
        opened.extend(re.findall(r"\[image-audit\] (?:open|no memory|mprotect failed).*", text))
        for m in re.finditer(r'\[image-audit\] read ([0-9A-F]{8})\+(\d+)', text):
            va, size = int(m[1], 16), int(m[2])
            image = next((i for i in images if i.in_code(va)), None)
            if image is None:
                continue
            reads += 1
            starts = [a for a, _ in image.keep]
            k = bisect.bisect_right(starts, va) - 1
            if k < 0 or va + size > image.keep[k][1]:
                missed.append((image.file, hex(va), size))
    print(json.dumps(dict(reads=reads, missed=len(missed), first=missed[:40], opened=opened[:40]), indent=1))
    return 1 if missed or opened or not reads else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--out', type=Path)
    group.add_argument('--audit', type=Path, nargs='+')
    args = parser.parse_args()
    if args.audit:
        raise SystemExit(audit(args.audit))
    args.out.mkdir(parents=True, exist_ok=True)
    try:
        print(json.dumps(write(args.out), indent=1))
    except ValueError as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
