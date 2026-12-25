"""Compare option-off and empty-whitelist lifts over a fixed catalog sample."""
import ast
import hashlib
import json
from pathlib import Path
import random
import re
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root/'tools'))
from lift_game import (analyze_pe, build_iat_map, BoundedDisassembler,
                       CheckedLifter, complete_eh_owner, emit_functions, lift_function_linear)
from lift_splitsecond import apply_host_adapter, catalog_options

# Audit the gates as well as running both emission paths below.
for name in ('lift_game.py', 'lift_splitsecond.py'):
    source = (root/'tools'/name).read_text(encoding='utf-8')
    tree = ast.parse(source)
    for number, line in enumerate(source.splitlines(), 1):
        if 'x87_local' in line or 'x87_requested' in line:
            print(f'{name}:{number}: {line.strip()}', flush=True)
    if name == 'lift_game.py':
        guards = [n for n in ast.walk(tree) if isinstance(n, ast.If)
                  and ast.unparse(n.test) == 'x87_locals is not None and address in x87_locals']
        calls = [n for n in ast.walk(tree) if isinstance(n, ast.Call) and
                 isinstance(n.func, ast.Name) and n.func.id == 'lower']
        if len(guards) != 1 or len(calls) != 1 or calls[0] not in ast.walk(guards[0]):
            raise SystemExit('FAIL: lowering is not guarded by option and whitelist')
    elif 'if args.x87_locals:' not in source or 'x87_requested = None' not in source:
        raise SystemExit('FAIL: option parsing guard missing')

specs = {s['name']:s for s in json.loads((root/'config/modules.json').read_text(encoding='utf-8'))['modules']
         if not s.get('excluded')}
catalog = {}
for name in specs:
    report = root/'generated'/name/'report.json'
    if not report.is_file():
        raise SystemExit(f'FAIL: missing catalog for {name}')
    catalog[name] = {int(x,0) for x in json.loads(report.read_text(encoding='utf-8'))['dispatch_entries']}

all_pairs = sorted((name, va) for name, entries in catalog.items() for va in entries)
selected = set(random.Random(0xD5A87).sample(all_pairs, min(300, len(all_pairs))))
whitelist = json.loads((root/'config/x87-locals.json').read_text(encoding='utf-8'))['functions']
selected.update((x['module'], int(x['va'],0)) for x in whitelist)
targets = (0x006EB020, 0x006E8C60, 0x006BF520, 0x006FF690, 0x00651400,
           0x006DBFA0, 0x006F4C40, 0x006C6030, 0x006B9B10)
selected.update(('splitsecond', va) for va in targets)
profile = root/'.relay-scratch/g37/runB/sp-symbol.txt'
if not profile.is_file():
    raise SystemExit('FAIL: profile symbol list missing')
profile_vas = []
for line in profile.read_text(encoding='utf-8', errors='replace').splitlines():
    match = re.search(r'\bsub_([0-9A-Fa-f]{8})\b', line)
    if match:
        va = int(match[1], 16)
        if va not in profile_vas:
            profile_vas.append(va)
        if len(profile_vas) == 400:
            break
for va in profile_vas:
    selected.update((name, va) for name, entries in catalog.items() if va in entries)
missing = sorted((name,va) for name,va in selected if name not in catalog or va not in catalog[name])
if missing:
    raise SystemExit(f'FAIL: selected entries missing from catalog: {missing[:10]}')

scratch_root = root/'.relay-scratch/g37/runD'
scratch_root.mkdir(parents=True, exist_ok=True)
scratch = Path(tempfile.mkdtemp(prefix='identity-d5-', dir=scratch_root))
compared = excluded = 0
for name in sorted(specs):
    addresses = sorted(va for module,va in selected if module == name)
    if not addresses:
        continue
    spec = specs[name]
    image = root/'generated/input'/spec['file']
    info = analyze_pe(str(image)); imports = build_iat_map(info)
    _, options = catalog_options(spec)
    decoder = BoundedDisassembler(image.read_bytes(), info.image_base, info.sections,
                                  jump_tables=options.get('jump_tables'))
    entries = catalog[name]
    accepted = []
    for va in addresses:
        f = decoder.disassemble_function(va, imports)
        complete_eh_owner(decoder, f, imports)
        insns = sorted({i.address:i for b in f.blocks.values() for i in b.instructions}.values(),key=lambda i:i.address)
        body = lift_function_linear(CheckedLifter(iat_map=imports, lifted=entries, precise_sbb=True, precise_carry=True),
                                    f'sub_{va:08X}', insns, set(f.blocks), va,
                                    indirect_targets=f.jump_targets, eh_resume=f.eh_resume)
        try:
            adapted = apply_host_adapter(spec, 0, '#include "functions.h"\n' + body)
        except (ValueError, KeyError, IndexError) as exc:
            excluded += 1
            print(f'excluded adapter {name}:{va:08X}: {exc}', flush=True)
            continue
        if adapted != '#include "functions.h"\n' + body:
            excluded += 1
            print(f'excluded adapter {name}:{va:08X}', flush=True)
            continue
        accepted.append(va)
    for label, opt in (('absent', None), ('empty', set())):
        functions = {}
        for va in accepted:
            f = decoder.disassemble_function(va, imports)
            complete_eh_owner(decoder, f, imports)
            f.blocks.clear(); f.calls_to.clear(); f.jump_targets.clear()
            functions[va] = f
        emit_functions(scratch/label/name, imports, decoder, functions,
                       label=name, header_name='functions.h', chunk_prefix='functions',
                       additional_entries=entries, x87_locals=opt)
    left = scratch/'absent'/name; right = scratch/'empty'/name
    a = {p.name:p for p in left.iterdir() if p.suffix in ('.c','.h')}
    b = {p.name:p for p in right.iterdir() if p.suffix in ('.c','.h')}
    if set(a) != set(b) or any(hashlib.sha256(a[k].read_bytes()).digest() != hashlib.sha256(b[k].read_bytes()).digest() for k in a):
        raise SystemExit(f'FAIL: {name} generated bytes differ; see {scratch}')
    compared += len(accepted)
    print(f'{name}: compared {len(accepted)} functions in {len(a)} files', flush=True)
if not compared:
    raise SystemExit('FAIL: no functions compared')
print(f'OK: compared={compared} excluded={excluded} profile_symbols={len(profile_vas)} seed=0xD5A87', flush=True)
