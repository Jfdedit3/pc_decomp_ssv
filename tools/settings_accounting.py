"""Per-run physical accounting for SplitSecond settings. No persistent match credit."""
from collections import Counter
from dataclasses import dataclass
import hashlib
from pathlib import Path

from generated_roster import distinct_sources, owners


def digest(data):
    return hashlib.sha256(data).hexdigest()


@dataclass(frozen=True)
class Observation:
    source: Path
    lean: bool
    parent: tuple
    matches: tuple
    path: Path
    output: str


class SettingsPlan:
    def __init__(self, root, generated, output, lifted, pinned, split_names):
        self.game = generated / 'splitsecond'
        self.root = root
        self.output = output
        self.inputs = {p: h for p, h in pinned.items() if p.parent == self.game and p.suffix == '.c'}
        physical = [p for p in lifted if p.parent == self.game]
        distinct_sources(physical)
        if set(physical) != self.inputs.keys():
            raise ValueError('SplitSecond inputs differ from the selected physical roster')
        self.split = {p for p in physical if p.name in split_names}
        self.expected = {(p, False) for p in physical} | {(p, True) for p in self.split}
        self.results = {}

    def job(self, task):
        source, flags = task
        lean = source in self.split and '-DRECOMP_X87_LEAN' in flags
        return source, lean

    def validate(self, tasks):
        jobs = [self.job(t) for t in tasks if t[0].parent == self.game]
        if len(jobs) != len(self.expected) or set(jobs) != self.expected:
            raise ValueError('SplitSecond jobs differ from the expected full/lean roster')

    def check_input(self, source, raw):
        if self.inputs.get(source) != digest(raw):
            raise ValueError(f'Unexpected or changed settings input: {source}')

    def observe(self, source, lean, raw, before, after, transformed, matches, path, text):
        self.check_input(source, raw)
        if owners(raw) != owners(transformed):
            raise ValueError(f'Settings parent changed exported owners: {source}')
        if any(not isinstance(k, str) or type(v) is not int or v < 0 for k, v in matches.items()):
            raise ValueError(f'Invalid settings counters: {source}')
        # A child records the whole-parent observation, including zero and invalid keys.
        parent = self.inputs[source], digest(before), digest(after), digest(transformed)
        return Observation(source, lean, parent, tuple(sorted(matches.items())), path, digest(text))

    def accept(self, task, obj, result):
        """Called only by the collector, after a successful compile or exact input reuse."""
        source, lean = key = self.job(task)
        if source.parent != self.game and result is None:
            return
        if (key not in self.expected or key in self.results or result is None
                or (result.source, result.lean) != key):
            raise ValueError(f'Unexpected, duplicate or swapped settings result: {key}')
        suffix = '_lean' if lean else ''
        stem = source.stem + suffix
        expected = self.output / 'obj' / source.relative_to(self.root).with_name(stem + '.o')
        patched = self.output / 'patched' / 'splitsecond' / (stem + '.c')
        if (obj != expected or not obj.is_file()
                or result.path != (source if result.output == self.inputs[source] else patched)):
            raise ValueError(f'Wrong settings object or source destination: {key}')
        self.results[key] = result

    def counts(self):
        missing = self.expected - self.results.keys()
        if missing:
            raise ValueError(f'Missing settings jobs: {sorted(missing)[:5]}')
        distinct_sources(self.inputs)
        distinct_sources(result.path for result in self.results.values())
        for source in self.inputs:
            full = self.results[source, False]
            if source in self.split:
                lean = self.results[source, True]
                if (lean.parent, lean.matches) != (full.parent, full.matches):
                    raise ValueError(f'Conflicting settings parents or counters: {source}')
        for result in self.results.values():
            if digest(result.path.read_bytes()) != result.output:
                raise ValueError(f'Settings compile input changed: {result.path}')
        counts = Counter()
        for source in self.inputs:
            counts.update(dict(self.results[source, False].matches))
        return counts
