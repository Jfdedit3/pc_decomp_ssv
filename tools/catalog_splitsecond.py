"""Merge IDA boundaries, PE metadata, pointer tables and bounded lifter closure."""
from collections import Counter
from catalog_entry_quality import bogus_reason
import argparse
import hashlib
import json
from pathlib import Path
import time

import pefile
from lift_game import collect_functions, BoundedDisassembler, analyze_pe
from tools.disasm.disasm32 import eh_entries, prologue_starts

ROOT = Path(__file__).resolve().parents[1]
RANGES = [(0x401000, 0xB9AEE1), (0x1181000, 0x1970A00), (0x19758D0, 0x1977880)]
HELPERS = [0x19759D2, 0x1975AD5, 0x1976BF9, 0x197784F, 0x1977878]


def prune_existing(image):
    """Apply the same quality rule to reported trap candidates, without rediscovery."""
    catalog_path = ROOT / 'config/splitsecond.functions.json'
    document = json.loads(catalog_path.read_text())
    report = json.loads((ROOT / 'generated/splitsecond/report.json').read_text())
    info = analyze_pe(str(image))
    decoder = BoundedDisassembler(image.read_bytes(), info.image_base, info.sections)
    from lift_game import build_iat_map
    imports = build_iat_map(info)
    candidates = {int(a, 0) for a in report['functions_with_unconditional_traps']}
    # Metadata seeds remain reviewable even if their bytes look suspect.
    protected = {f['address'] for f in document['functions'] if 'EH metadata' in f.get('provenance', '')}
    protected.update(HELPERS)
    protected.add(info.image_base + info.entry_point_rva)
    protected.update(info.image_base + e.rva for e in info.exports)
    # Keep explicit debugbreak-return stubs even on repeated pruning passes.
    existing = {f['address'] for f in document['functions']}
    ida_records = json.loads((ROOT / 'original/ida/catalog.json').read_text())['functions']
    for record in ida_records:
        address = record['address']
        if address in candidates and address not in existing and decoder.read_bytes(address, 2) in (b'\xcc\xc3', b'\xcc\xc2'):
            document['functions'].append(record)
    document['functions'].sort(key=lambda f: f['address'])
    dropped = {}
    for address in sorted(candidates - protected):
        try:
            function = decoder.disassemble_function(address, imports)
            reason = bogus_reason(function, decoder.read_bytes) if function else None
        except ValueError:
            reason = None
        if reason:
            dropped[hex(address)] = reason
    document['functions'] = [f for f in document['functions'] if hex(f['address']) not in dropped]
    document['excluded_bogus_entries'] = sorted(dropped, key=lambda a: int(a, 0))
    document['quality_filter'] = 'privileged/BCD or breakpoint-padding weak entries; metadata seeds protected'
    catalog_path.write_text(json.dumps(document, indent=2) + '\n')
    audit = dict(before=report['functions'], after=len(document['functions']), dropped=dropped,
                 image_sha256=hashlib.sha256(image.read_bytes()).hexdigest())
    (ROOT / 'research/p2b-catalog-pruned.json').write_text(json.dumps(audit, indent=2) + '\n')
    print(f"Pruned {len(dropped)} entries; retained {len(document['functions'])}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prune-existing', action='store_true', help='Apply quality filtering to existing trap evidence without graph regeneration')
    parser.add_argument('--image', type=Path, help='Private immutable image used for prune evidence')
    args = parser.parse_args()
    if args.prune_existing:
        prune_existing(args.image or ROOT / 'original/dump/SplitSecond.clean.exe')
        return
    started = time.monotonic()
    binary = ROOT / 'original/dump/SplitSecond.clean.exe'
    # Read the current reconstruction at each invocation; never reuse analysis-copy bytes.
    raw = binary.read_bytes()
    pe = pefile.PE(data=raw)
    info = analyze_pe(str(binary))
    decoder = BoundedDisassembler(raw, info.image_base, info.sections)
    def valid(a):
        return any(lo <= a < hi for lo, hi in RANGES) and a != 0x1E17078
    ida = json.loads((ROOT / 'original/ida/catalog.json').read_text())
    records = {f['address']: f for f in ida['functions'] if valid(f['address'])}
    ida_set = set(records)
    original_lifter = json.loads((ROOT / 'research/splitsecond-discovery.json').read_text())
    original_set = {int(a, 0) for a in original_lifter['entries']}
    seeds = set(HELPERS) | original_set
    seeds.add(info.image_base + info.entry_point_rva)
    seeds.update(info.image_base + e.rva for e in info.exports if valid(info.image_base + e.rva))
    eh = set()
    for lo, hi in RANGES:
        eh.update(eh_entries(decoder.read_bytes, lo, hi))
    seeds.update(eh)
    # Initterm call arguments recover stripped __xi_a/__xc_a boundary symbols.
    for table in ida.get('crt_tables', []):
        for slot in range(table['begin'], table['end'], 4):
            data = decoder.read_bytes(slot, 4)
            if data and len(data) == 4:
                target = int.from_bytes(data, 'little')
                if valid(target):
                    seeds.add(target)
    # Pointer evidence is optional: switch labels and embedded text are not proven entries.
    def pointer_data(slot):
        return any(s.name in {'.rdata', '.data', '.tls', 'Sidata'} and
                   info.image_base + s.virtual_address <= slot < info.image_base + s.va_end
                   for s in info.sections)
    pointers = {p['target'] for p in ida['data_pointers'] if valid(p['target']) and pointer_data(p['slot'])}
    tables = {}
    for switch in ida.get('switches', []):
        if switch['element_size'] != 4 or not 1 <= switch['count'] <= 4096:
            continue
        data = decoder.read_bytes(switch['table'], switch['count'] * 4)
        if data and len(data) == switch['count'] * 4:
            import struct
            targets = struct.unpack('<' + 'I' * switch['count'], data)
            if all(valid(t) for t in targets):
                tables[switch['table']] = switch['count']
    for address in seeds:
        if valid(address):
            records.setdefault(address, dict(address=address, provenance='PE export/OEP, EH metadata, helper or lifter closure'))
    _, _, decoder, functions, rejected = collect_functions(
        binary, list(records.values()), compact=True, pointer_entries=pointers,
        optional_entries=pointers - set(records), code_ranges=RANGES,
        jump_tables=tables,
        excluded_entries={0x1E17078}, reject_catalog=True, label='Catalog')
    # Do not silently drop a metadata-proven entry. Weak pointer/closure seeds
    # decoding privileged/BCD operations are data/interior candidates, not code.
    protected = seeds | {f['address'] for f in ida['functions'] if f.get('name', '').startswith(('__eh', '__unwind'))}
    dropped = {}
    for address, function in list(functions.items()):
        reason = bogus_reason(function, decoder.read_bytes)
        if reason and address not in protected:
            dropped[hex(address)] = reason
            del functions[address]
    final = []
    sections = Counter()
    for address in sorted(functions):
        record = records.get(address, dict(address=address, provenance='Pointer/callback/switch/direct-call closure'))
        section = next((s.name for s in info.sections if info.image_base + s.virtual_address <= address < info.image_base + s.va_end), '?')
        record['section'] = section
        sections[section] += 1
        final.append(record)
    out = dict(functions=final, method='IDA auto-analysis + PE exports/OEP + EH + data tables + callback/switch call-graph closure',
               image_sha256=hashlib.sha256(raw).hexdigest(), excluded_host_stubs=['0x01E17078'],
               jump_tables={hex(a): n for a, n in tables.items()},
               excluded_bogus_entries=sorted(dropped, key=lambda a: int(a, 0)))
    (ROOT / 'config/splitsecond.functions.json').write_text(json.dumps(out, indent=2) + '\n')
    report = dict(ida=len(ida_set), original_lifter=len(original_set), final=len(final),
                  ida_only=len(ida_set - original_set), lifter_only=len(original_set - ida_set),
                  sections=dict(sections), eh_seeds=len(eh), data_pointer_targets=len(pointers),
                  ida_switches=len(ida.get('switches', [])), declared_switch_tables=len(tables),
                  dropped_bogus_entries=dropped, rejected_entries=rejected, wall_seconds=time.monotonic() - started,
                  rejected_details=decoder.rejected_details,
                  image_sha256=out['image_sha256'])
    (ROOT / 'research/p2a-catalog.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({k: v for k, v in report.items() if k != 'rejected_entries'}, indent=2))


if __name__ == '__main__':
    main()
