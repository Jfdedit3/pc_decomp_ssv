"""The generated SplitSecond report selects inputs. Directory leftovers never add jobs."""
import hashlib
import re
import stat


def distinct_sources(paths):
    seen = set()
    for path in paths:
        info = path.stat()
        key = info.st_dev, info.st_ino
        if (not stat.S_ISREG(info.st_mode) or str(path.resolve(strict=True)) != str(path)
                or key in seen or info.st_nlink != 1):
            raise ValueError(f'Invalid or aliased generated source: {path}')
        seen.add(key)


def report_sources(directory, report, *, partial=False):
    """Match lift_game.emit_functions numbering. Only isolated scratch seeds may be sparse."""
    names = report.get('sources')
    if (report.get('status') != 'GENERATED' or not isinstance(names, list) or not names
            or any(name != f'functions_{index:04d}.c' for index, name in enumerate(names))):
        raise ValueError(f'Invalid generated source list: {directory}')
    files = []
    for name in names:
        source = directory / name
        if partial and not source.exists():
            continue
        if not source.is_file():
            raise ValueError(f'Missing generated source: {source}')
        files.append(source)
    distinct_sources(files)
    return files


def owners(text):
    return [int(a, 16) for a in re.findall(rb'^void sub_([0-9A-F]{8})\(void\) \{', text, re.M)]


def inventory(directory, report, *, partial=False):
    """Bind the exact read to ordered exported headers and the report's dispatch table.

    The emitter batches sorted entries in groups of 100 with additional byte splits.
    This checks current consistency, not historical ownership or operand provenance.
    """
    sources = report_sources(directory, report, partial=partial)
    entries = [int(a, 0) for a in report['dispatch_entries']]
    if entries != sorted(set(entries)) or len(entries) != report['functions']:
        raise ValueError(f'Invalid generated dispatch: {directory}')
    positions = {a: i for i, a in enumerate(entries)}
    end = 0
    units = {}
    for source in sources:
        data = source.read_bytes()
        addresses = owners(data)
        start = positions.get(addresses[0], -1) if addresses else -1
        if (start < end or (not partial and start != end)
                or start % 100 + len(addresses) > 100
                or entries[start:start + len(addresses)] != addresses):
            raise ValueError(f'Generated owners differ from dispatch: {source}')
        end = start + len(addresses)
        units[source] = (addresses, hashlib.sha256(data).hexdigest())
    if not partial and end != len(entries):
        raise ValueError(f'Incomplete generated dispatch: {directory}')
    return units


class FunctionSources:
    """Supply the folder.glob interface of check_fps_sites over already selected files."""
    name = 'splitsecond'

    def __init__(self, sources):
        self.paths = [p for p in sources if p.name.startswith('functions_')]

    def glob(self, pattern):
        if pattern != 'functions_*.c':
            raise ValueError(f'Unexpected generated source pattern: {pattern}')
        return iter(self.paths)
