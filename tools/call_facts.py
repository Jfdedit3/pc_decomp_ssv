"""What is known about calls between lifted bodies: dead flags, and bodies that only jump to another one (load).

Flags: which bodies need the arithmetic flags of their caller, and which callers look at the flags of a body that returned.

Every lifted body hands its four flag variables over at each call and each `ret` (RECOMP_FLAGS_OUT). Compilers keep no flags across a
call, so nearly all of these values are never read. This tool follows the variables through the C text of all lifted bodies, backwards
and over calls, until nothing changes, and writes config/call_flags.json:
    in    bodies that may read a flag before they set it: calls to them hand the flags over
    out   bodies whose flags may be read after they returned (or passed on by a body like that): their `ret` hands them back
Everything else is left out by guest_address.fold (statement RECOMP_FLAGS_DEAD). Two things are proven for calls and jumps through a
register or memory (into other modules and the host too), else the tool gives up:
    - no body that a pointer or the host can reach reads flags on entry. Pointers come from the image: a reader whose address stands there
      (names, tables, floats: any four bytes) or in a source of the host must lie inside a function: it splits an instruction of another body or another body runs into it
      (inner()), or it is in READERS_SEEN. Jumps through a table hand the flags over.
    - nobody reads flags after an unknown target returned. Exceptions: bodies that split an instruction and that no call or jump names,
      and calls to addresses outside every module, which end in a fault (both: data that was lifted as code).
The host does not look at flags, it saves and restores them (core.c). The bodies of the game's SecuROM sections (NEVER_RUN), which the
port does not execute, keep all flags. The tool stops at a form that it does not know.

    python tools/call_facts.py [--jobs 2]          (only after a new lift: config/call_flags.json holds the digest of the texts,
                                                   a build with other texts keeps all flags)"""
import argparse
from bisect import bisect_right
from collections import defaultdict
from concurrent.futures import ProcessPoolExecutor
from functools import lru_cache
import hashlib
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
# Lifted for completeness only (P1: the rebuilt EXE starts at the original entry point, no SecuROM section is executed).
NEVER_RUN = {"splitsecond": range(0x01181000, 0x01E18000)}
# Readers of flags on entry that inner() does not settle, looked at in the image one by one (2026-12-23); no function starts there:
READERS_SEEN = {"splitsecond": {
    0x005A7265, 0x006F0800, 0x00735F08, 0x0073E32A, 0x007518C8, 0x00757838, 0x00758D58, 0x0075FA3B, 0x008F1134,     # in jump and byte tables
    0x007487F8, 0x00748D81, 0x0074938C, 0x00753153, 0x007531B3, 0x00763A57,         # the last bytes of a call, a mov, a mov, jmp eax (2), a call
    0x0061CC0E, 0x006ADF04,                                                         # after test ah, 5; between fdiv and fstp
    0x00758B23, 0x007589C8, 0x008F2086, 0x00B18FE8}}                                # memcpy's filler; after a call (2); the end of a string compare
OUTPUT = ROOT / "config/call_flags.json"
NAMES = {"_flag_k": 1, "_flag_a": 2, "_flag_b": 4, "_cf": 8}
EVERY = 15
SAVED = 16                    # the flags in the word of a pushfd, between it and its popfd
BODY = re.compile(r"^void (sub_[0-9A-F]{8})\(void\) \{[^\n]*\n(.*?)^\}", re.S | re.M)
COMMENT = re.compile(r"/\*.*?\*/")
# pushfd .. popfd of the SecuROM replacements 01E1EB70 to 01E1EC00: a counter is changed, the word goes back into the flags. Nothing else
# sees the word (it stays below esp), so the pushfd reads the flags only for those who read them after the popfd.
PAIR = re.compile(
    r"^    PUSH32\(esp, (?P<read>recomp_eflags)\(_flag_k, _flag_a, _flag_b, _cf, _df\)\);\s*\n    PUSH32\(esp, eax\);\s*\n    PUSH32\(esp, edx\);\s*\n"
    r"    eax = MEM32\(0x\w+\);\s*\n    edx = MEM32\(0x\w+\);\s*\n"
    r"    _flag_a = \(uint32_t\)\(MEM32\(eax\)\); _flag_b = \(uint32_t\)\(edx\);\s*\n    _cf = [^\n]*\n"
    r"    MEM32\(eax\) = MEM32\(eax\) [-+] edx;\s*\n    _flag_k = FK_(?:ADD|CMP);\s*\n    edx = POP32_VAL\(esp\);\s*\n    eax = POP32_VAL\(esp\);\s*\n"
    r"    \{ uint32_t _fl = POP32_VAL\(esp\);\s*\n      _flag_k = FK_EFLAGS; _flag_a = _fl; _flag_b = 0;\s*\n"
    r"      _cf = _fl & 1u; _df = \(_fl & 0x400u\) \? -1 : 1; (?P<back>\})", re.M)
TOKEN = re.compile(
    r"(?P<pushed>\brecomp_flags_pushed\([^()]*\))|(?P<popped>\brecomp_flags_popped\b)|(?P<assign>\b(?:_flag_[kab]|_cf)\s*=(?!=))|(?P<name>\b(?:_flag_[kab]|_cf)\b)"
    r"|(?P<ret>\bRECOMP_FLAGS_OUT\(\); esp \+= \d+; \{ (?:RECOMP_EH_LEAVE\(\); )?RECOMP_REGS_OUT\(\); return; \})"
    r"|(?P<back>\bRECOMP_FLAGS_IN\(\))|(?P<publish>\bRECOMP_FLAGS_OUT\b)"
    r"|\bRECOMP_CALL\((?P<call>\w+)\)|\bRECOMP_ICALL\((?P<icall>0x[0-9A-F]+u\)|)|(?P<table>\b_itail_tgt = \(uint32_t\)\(MEM(?:32|8|16)\([^;\n]*(?:\*|\+ \(?-?0x[0-9A-F]{5}))|\bRECOMP_ITAIL\((?P<tail>0x[0-9A-F]{8}u|_itail_tgt)\)|(?P<strange>\bRECOMP_(?:ITAIL|FLAGS_\w+|\w*CALL\w*|TAIL\w*|RET_JUMP)\b)"
    r"|(?P<always>\bif \((?:0x)?0*[1-9A-F][0-9A-F]*u?\))|(?P<cond>\b(?:if|while|for|else|do|switch|case|default)\b)"
    r"|\bgoto (?P<goto>\w+)|(?P<leave>\breturn\b)|(?P<open>\{)|(?P<close>\})|(?P<semi>;)|(?P<question>\?|&&|\|\|)")
LABEL = re.compile(r"^\s*(L_[0-9A-F]+|_ljump):")

# events of a line, in the order of execution: (kind, value)
USE, SET, JUMP, STOP, CALL, ICALL, BACK, EXIT, TAIL, PUSHED, POPPED = range(11)


def events(line, state):
    """state: braces that are open over lines, True where their content always runs"""
    out, held, conditional = [], [], False         # held: the assignments whose value is being read: [flag, always, flags in the value]
    position = 0
    for m in TOKEN.finditer(line):
        always = not conditional and all(state)
        if m["semi"]:
            out += [(SET, h) for h in held]
            held, conditional = [], False
        elif m["assign"]:
            if held and line[position:m.start()].strip():
                raise SystemExit(f"assignment inside an assignment: {line}")
            held.append([NAMES[m[0].split("=")[0].strip()], always, 0])         # a = b = value;
        elif m["name"]:
            if held:
                for h in held:
                    h[2] |= NAMES[m[0]]
            else:
                out.append((USE, NAMES[m[0]]))
        elif m["pushed"] or m["popped"]:
            out.append((PUSHED if m["pushed"] else POPPED, 0))
        elif m["question"]:
            pass
        elif m["ret"]:
            out += [(EXIT, always), *([(STOP, 0)] if always else [])]
        elif m["back"]:
            out.append((BACK, always))
        elif m["publish"]:
            out.append((EXIT, False))                                     # the native entries of tools/fmod_dsp_adapters.py
        elif m["table"]:
            out.append((USE, EVERY))                        # a jump through a table may enter a false body that reads them
        elif m["strange"]:
            raise SystemExit(f"unknown form: {line}")
        elif m["call"]:
            out.append((CALL, m["call"]))
        elif m["icall"] is not None:
            out.append((ICALL, m["icall"]))
        elif m["tail"]:
            out.append((TAIL, m["tail"]))
        elif m["always"]:
            pass
        elif m["cond"]:
            conditional = True
        elif m["goto"]:
            out.append((JUMP, m["goto"]))
            if always:
                out.append((STOP, 0))
        elif m["leave"]:
            if always:
                out.append((STOP, 0))
        elif m["open"]:
            state.append(not conditional)
            conditional = False
        elif m["close"]:
            if state:
                state.pop()
            conditional = False
        position = m.end()
    if held:
        raise SystemExit(f"assignment over two lines: {line}")
    return out


class Body:
    def __init__(self, text):
        self.lines, self.labels, state, call = [], {}, [], None
        started = False
        text = PAIR.sub(lambda m: m[0].replace("recomp_eflags", "recomp_flags_pushed")[:-1] + "recomp_flags_popped }", COMMENT.sub("", text))
        for line in text.split("\n"):
            label = LABEL.match(line)
            if label:
                self.labels[label[1]] = len(self.lines)
            if "RECOMP_ENTER(" in line:
                started, state = True, []
                continue
            if not started:
                continue
            found = events(line, state)
            for k, (kind, value) in enumerate(found):
                if kind in (CALL, ICALL):
                    call = value if kind == CALL else "*" + value.rstrip("u)")
                elif kind == BACK:
                    found[k] = (BACK, (call, value))
                    call = None
            self.lines.append(found)
        self.fixed = not any(kind in (CALL, ICALL, EXIT, TAIL) for line in self.lines for kind, _ in line)

    def live(self, out, needs):
        """out: flags that callers of this body read; needs(callee) -> flags. -> (live at entry, {callee: flags read after it}, places)"""
        n = len(self.lines)
        at = [0] * (n + 1)
        after = defaultdict(int)
        while True:
            changed = False
            for i in range(n - 1, -1, -1):
                live = at[i + 1]
                for kind, value in reversed(self.lines[i]):
                    if kind == USE:
                        live |= value
                    elif kind == SET:
                        flag, always, read = value
                        if live & flag:             # a value for a flag that nobody reads counts as not read
                            live = (live & ~flag if always else live) | read
                    elif kind == JUMP:
                        live |= at[self.labels[value]] if value in self.labels else EVERY
                    elif kind == STOP:
                        live = 0
                    elif kind == EXIT:
                        live |= out
                    elif kind == CALL:
                        live |= needs(value)
                    elif kind == ICALL:
                        live |= needs("*")
                    elif kind == POPPED:
                        live |= SAVED if live else 0
                    elif kind == PUSHED:
                        live = live & EVERY | (EVERY if live & SAVED else 0)
                    elif kind == TAIL:
                        live |= needs(value) | out
                        after[value] |= out
                    elif kind == BACK:
                        after[value[0]] |= live
                        if value[1]:
                            live = 0
                if live != at[i]:
                    at[i], changed = live, True
            if not changed:
                return at[0], {k: v for k, v in after.items() if v}


def read(path):
    text = path.read_text(encoding="latin-1").replace("\r\n", "\n")
    return {m[1]: Body(m[2]) for m in BODY.finditer(text)}


def solve(folder, paths, pool, images):
    module = folder.name
    bodies, digest = {}, hashlib.sha256()
    for path, found in zip(paths, pool.map(read, paths, chunksize=8)):
        digest.update(path.read_bytes())
        bodies.update(found)
    entry, out = defaultdict(int), defaultdict(int)
    users = defaultdict(set)
    for name, body in bodies.items():
        for line in body.lines:
            for kind, value in line:
                if kind == CALL:
                    users[value].add(name)
                elif kind == TAIL and value != "_itail_tgt":
                    users["sub_" + value[2:10]].add(name)
    places = set()

    def needs(callee):
        """Nothing for a pointer (proven below; for tables see events()), for a function of the host and for an address that was not lifted
        (a jump there ends in a fault)."""
        return entry.get("sub_" + callee[2:10] if callee.startswith("0x") else callee, 0)

    def returns(callee):
        """Data that was lifted as code calls addresses outside every module (call 0xE8E2E9C1): such a call ends in a fault."""
        return not callee.startswith("*0x") or any(int(callee[1:], 16) in image for image in images)

    work = set(bodies)
    while work:
        name = work.pop()
        live, after = bodies[name].live(out[name], needs)
        if live & ~entry[name]:
            entry[name] |= live
            work |= users[name]
        for callee, flags in after.items():
            callee = str(callee)
            if callee.startswith("0x"):
                callee = "sub_" + callee[2:10]
            if callee not in bodies:
                if returns(callee):
                    places.add((name, callee, flags))
            elif flags & ~out[callee]:
                out[callee] |= flags
                work.add(callee)
    never = NEVER_RUN.get(module, ())
    number = lambda name: int(name[4:], 16)
    readers = {number(n) for n, flags in entry.items() if flags} - set(never) - READERS_SEEN.get(module, set())
    split, flowed = inner(folder, paths, readers | {number(name) for name, _, _ in places})
    places = {p for p in places if number(p[0]) not in never and not (number(p[0]) in split and not users[p[0]])}
    return (module, digest.hexdigest(), len(bodies), {k: v for k, v in entry.items() if v}, {k: v for k, v in out.items() if v}, sorted(places),
            sorted(n for n in readers - split - flowed if in_image(folder, n) or n in named()))


@lru_cache(1)
def image(folder):
    """-> base, preferred base, bytes, [(address of the section, its place in the file, size)]"""
    entry = next(m for m in modules() if m["name"] == folder.name)
    data = (folder.parent / "input" / entry["file"]).read_bytes()
    base, preferred = (int(entry[key], 0) for key in ("base", "preferred_base"))
    word = lambda at, size=4: int.from_bytes(data[at:at + size], "little")
    pe = word(0x3C)
    table = pe + 24 + word(pe + 20, 2)
    return base, preferred, data, [(base + word(at + 12), word(at + 20), word(at + 16)) for at in range(table, table + 40 * word(pe + 6, 2), 40)]


def in_image(folder, address):
    base, preferred, data, _ = image(folder)            # as an address before relocation, or as an offset from the base (export table)
    return any((address - base + start).to_bytes(4, "little") in data for start in {preferred, 0})


def length(folder, address):
    """Bytes of a call, jmp or ret; 1 for other forms"""
    _, _, data, sections = image(folder)
    at = next((address - start + place for start, place, size in sections if start <= address < start + size), None)
    if at is None or data[at] != 0xFF:
        return 1 if at is None else {0xE8: 5, 0xE9: 5, 0xC2: 3, 0xEB: 2}.get(data[at], 1)
    mode, low = data[at + 1] >> 6, data[at + 1] & 7
    if mode == 3:
        return 2
    return 2 + (low == 4) + (1 if mode == 1 else 4 if mode == 2 or low == 5 or low == 4 and data[at + 2] & 7 == 5 else 0)


def inner(folder, paths, wanted):
    """Which of the addresses lie inside an instruction of a body that starts elsewhere, and which ones such a body runs into."""
    split, flowed, order = set(), set(), sorted(wanted)
    for path in paths if order else ():
        for m in BODY.finditer(path.read_text(encoding="latin-1").replace("\r\n", "\n")):
            own = int(m[1][4:], 16)
            at = [(int(address, 16), name) for address, name in re.findall(r"/\* 0x([0-9A-F]{8}): (\w+)", m[2])]
            for (here, name), (following, _) in zip(at, [*at[1:], (0, "")]):
                if name in ("ret", "retf", "jmp", "call", "int3", "ud2", "hlt"):
                    end = here + length(folder, here)                                   # what follows may be another function
                    flows = False
                else:
                    flows = here < following <= here + 15
                    end = following if flows else here
                k = bisect_right(order, here)
                while k < len(order) and order[k] <= end:
                    if order[k] != own and order[k] < end:
                        split.add(order[k])
                    elif order[k] != own and flows:
                        flowed.add(order[k])
                    k += 1
    return split, flowed


# A body that is one jump to another body.
THUNK = re.compile(rb"^void sub_([0-9A-F]{8})\(void\) \{(?:(?!^\})[^\n]*\n)*?L_\1:\r?\n    goto L_([0-9A-F]{8}); /\* 0x\1: jmp [^\n]*\n"
                   rb"    \{ RECOMP_REGS_OUT\(\); return; \} /\* end of function \*/\r?\n    L_\2: RECOMP_ITAIL\(0x\2u\); \{ RECOMP_REGS_OUT\(\); return; \}\r?\n"
                   rb"    RECOMP_REGS_OUT\(\);\r?\n\}", re.M)


@lru_cache(1)
def named():
    """Every address that the host's code names: some of them are replaced in the dispatch table (void_dispatch_add)."""
    found = set()
    for path in sorted((ROOT / "android/host").glob("*.[chi]*")):
        found |= {int(n, 16) for n in re.findall(r"\b(?:0x|sub_)([0-9A-Fa-f]{6,8})u?(?:_lifted)?\b", path.read_text(encoding="utf-8", errors="replace"))}
    return found


def modules():
    return json.loads((ROOT / "config/modules.json").read_text(encoding="utf-8"))["modules"]


def lifted(folder):
    """The generated texts of a module: the ones that its report names, as in build_android.generated_sources."""
    report = json.loads((folder / "report.json").read_text(encoding="utf-8"))
    return sorted(folder / name for name in report["sources"])


def load(sources, replaced=()):
    """sources: the lifted texts of this build; replaced: addresses whose body gets native code in front of it.
    -> {module: {'bodies': the ones that a jump may enter without the dispatch table ('all': with the others); 'jumps': bodies that are one
    jump, with its target; 'never': NEVER_RUN; 'in', 'out': config/call_flags.json, only for modules whose texts are the ones it was made of}}"""
    flags = json.loads(OUTPUT.read_text(encoding="utf-8")) if OUTPUT.is_file() else {}
    host, facts, folders = named() | set(replaced), {}, defaultdict(list)
    for path in sources:
        if path.name.startswith("functions_"):
            folders[path.parent].append(path)
    for folder, paths in sorted(folders.items()):
        digest, bodies, jumps = hashlib.sha256(), set(), {}
        for path in sorted(paths):
            text = path.read_bytes()
            digest.update(text)
            bodies |= {int(n, 16) for n in re.findall(rb"^void sub_([0-9A-F]{8})\(void\) \{", text, re.M)}
            jumps.update({int(m[1], 16): int(m[2], 16) for m in THUNK.finditer(text)})
        jumps = {a: b for a, b in jumps.items() if b in bodies and a not in host and b not in host}
        for a in jumps:                                                 # a jump to a jump
            seen = {a}
            while jumps[a] in jumps and jumps[a] not in seen:
                seen.add(jumps[a])
                jumps[a] = jumps[jumps[a]]
        facts[folder.name] = {"all": bodies, "bodies": bodies - host, "never": NEVER_RUN.get(folder.name, ()),
                              "jumps": {a: b for a, b in jumps.items() if a != b and b not in jumps}}
        entry = flags.get(folder.name)
        if entry and entry["digest"] == digest.hexdigest():
            facts[folder.name].update({key: set(entry[key]) for key in ("in", "out")})
        elif entry:
            print(f"{folder.name}: new texts, run tools/call_facts.py; every call hands the flags over", flush=True)
    return facts


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--generated", type=Path, default=ROOT / "generated")
    parser.add_argument("modules", nargs="*")
    args = parser.parse_args()
    folders = [args.generated.resolve() / m["name"] for m in modules() if not args.modules or m["name"] in args.modules]
    items = [(folder, lifted(folder)) for folder in folders if (folder / "report.json").is_file()]
    images = [range(int(m["base"], 0), int(m["base"], 0) + int(m["size_of_image"], 0)) for m in modules()]
    result = {}
    with ProcessPoolExecutor(args.jobs) as pool:
        for item in items:
            module, digest, count, entry, out, places, pointed = solve(*item, pool, images)
            print(f"{module}: {count} bodies, {len(entry)} read flags on entry, {len(out)} hand flags back", flush=True)
            for name, callee, flags in places:
                print(f"  {name}: flags {flags:x} read after a call to {callee}")
            if pointed:
                raise SystemExit(f"{module}: a pointer may reach these readers of flags: {' '.join('%08X' % n for n in pointed)}; look at them (READERS_SEEN)")
            if places:
                print(f"  {module} keeps its flags: a caller of an unknown body reads them (or data was lifted as code)")
                continue
            result[module] = {"digest": digest, "in": sorted(entry), "out": sorted(out)}
    if not args.modules:
        OUTPUT.write_text(json.dumps(result, indent=1) + "\n", encoding="utf-8")
    else:
        for module, r in result.items():
            print(module, "in", len(r["in"]), "out", len(r["out"]))


if __name__ == "__main__":
    main()
