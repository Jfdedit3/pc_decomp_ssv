"""Inventory unlock readers and their transitive callers in the generated game.

Stack/EH stores are excluded. Selection lists and race setup intentionally use
unlock overrides; season/event progress mutators run in PROGRESS_BUILDERS.
"""
import re
from pathlib import Path
from port_settings_hooks import PROGRESS_BUILDERS

ROOT = Path(__file__).resolve().parents[1]

def inventory():
    functions = {}
    for path in (ROOT / "generated/splitsecond").glob("functions_*.c"):
        text = path.read_text(encoding="utf-8")
        starts = list(re.finditer(r"^void sub_([0-9A-F]{8})\(void\) \{", text, re.M))
        for i, match in enumerate(starts):
            body = text[match.end():starts[i+1].start() if i+1 < len(starts) else len(text)]
            functions[int(match[1], 16)] = (path, text.count("\n", 0, match.start()) + 1, body)
    callers = {address: set() for address in functions}
    direct = set()
    for address, (_, _, body) in functions.items():
        for line in body.splitlines():
            code = line.partition("/*")[0].strip()
            if not re.match(r"MEM(?:8|16|32)\(", code) and re.search(r"MEM8\(0x(?:D62B80|D62E30|D70B80|D62EE4)\)", code):
                direct.add(address)
        for call in re.findall(r"(?:RECOMP_CALL|RECOMP_TAIL)\(sub_([0-9A-F]{8})", body):
            target = int(call, 16)
            if target in callers: callers[target].add(address)
    reached = set(direct)
    pending = list(direct)
    while pending:
        for caller in callers[pending.pop()] - reached:
            reached.add(caller); pending.append(caller)
    rows = []
    for address in sorted(reached):
        path, line, body = functions[address]
        writes = []
        for instruction in body.splitlines():
            match = re.match(r"\s*MEM(?:8|16|32|64)\((.*?)\) =.*?/\* (0x[0-9A-F]+):", instruction)
            if match and not any(reg in match[1] for reg in ("esp", "FS_BASE")):
                writes.append(match[2])
        kind = "progress scope" if address in PROGRESS_BUILDERS else "unclassified stores (inspect saved-field candidates)" if writes else "query/stack/EH only"
        rows.append((address, path.relative_to(ROOT).as_posix(), line, address in direct, kind, writes))
    assert set(PROGRESS_BUILDERS) <= reached
    return rows


def saved_field_candidates():
    """Direct predicate users with stores resembling known saved fields.

    Offsets alone do not prove an object's type. Keep every candidate for review.
    Do not bound unit numbers: menu and session callers extend beyond unit 0260.
    """
    predicates = {'00775E40', '007749D0', '00779460', '00779480', '007794B0', '0047A810'}
    for path in sorted((ROOT / 'generated/splitsecond').glob('functions_*.c')):
        text = path.read_text(encoding='utf-8')
        for match in re.finditer(r'^void sub_([0-9A-F]{8})\(void\) \{.*?(?=^void |\Z)', text, re.M | re.S):
            body = match[0]
            uses = sorted(set(re.findall(r'(?:RECOMP_CALL|RECOMP_TAIL)\(sub_([0-9A-F]{8})', body)) & predicates)
            flags = sorted(set(re.findall(r'0x(D62B80|D62E30|D70B80|D62EE4)\)', body)))
            if not uses and not flags:
                continue
            stores = []
            for line in body.splitlines():
                store = re.match(r'\s*MEM(?:8|16|32)\((e\w\w) \+ 0x(139|138|84|F0|F4|F8|80)\) = .*?/\* (0x[0-9A-F]+):', line)
                if store and store[1] != 'esp':
                    stores.append(f'{store[3]} {store[1]}+{store[2]}')
            if stores:
                yield match[1], path.relative_to(ROOT).as_posix(), text.count('\n', 0, match.start()) + 1, uses, flags, stores

if __name__ == "__main__":
    for address, path, line, direct, kind, writes in inventory():
        print(f"{address:08X} {path}:{line} {'direct' if direct else 'caller'}; {kind}; stores={','.join(writes) or '-'}")
    print('Saved-field candidates (offsets require object-type verification):')
    for address, path, line, uses, flags, stores in saved_field_candidates():
        print(f'{address} {path}:{line} predicates={uses} flags={flags}; stores={stores}')
