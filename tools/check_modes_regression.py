"""Audit captured Deadline timeout/results/menu device cycles.

Each PREFIX<N>{grid,dnf,table,back}.txt is a chronological excerpt of the
game's log, accompanied by the corresponding .jpg screenshot. Excerpts may
overlap; only events after the last actual race start count. This deliberately
rejects a stale state=7 from an earlier race in an automation script.

python -I tools/check_modes_regression.py PREFIX --cycles 5
"""
import argparse
from pathlib import Path
import re


def last_state(text):
    states = re.findall(r"\[touchscene\].*?\bstate=(\d+)\b", text)
    if not states:
        raise ValueError("missing game state")
    return int(states[-1])


def audit(prefix, cycles):
    if cycles < 5:
        raise ValueError("the timeout regression requires at least five cycles")
    for cycle in range(cycles):
        stem = str(prefix) + str(cycle)
        captures = {}
        for phase in ("grid", "dnf", "table", "back"):
            path = Path(stem + phase + ".txt")
            captures[phase] = path.read_text(encoding="utf-8")
            screenshot = path.with_suffix(".jpg")
            if not screenshot.is_file() or screenshot.stat().st_size == 0:
                raise ValueError(f"missing screenshot: {screenshot}")
        grid = captures["grid"]
        if last_state(grid) != 6:
            raise ValueError(f"cycle {cycle}: grid capture is not running")
        start = re.findall(r"\[modes\] start ([^\r\n]+)", grid)
        if not start:
            raise ValueError(f"cycle {cycle}: no real race start")
        for phase in ("dnf", "table"):
            data = captures[phase]
            pos = data.rfind("[modes] start ")
            if pos < 0:
                raise ValueError(f"cycle {cycle}: start fell outside {phase} capture")
            data = data[pos:]
            if "[modes] countdown 0.000" not in data or last_state(data) != 7:
                raise ValueError(f"cycle {cycle}: {phase} does not prove a new timeout")
            if "diagnostic driver" in data:
                raise ValueError(f"cycle {cycle}: diagnostic limit in regression")
        back = captures["back"]
        terminal = back.rfind("state=7 ")
        if terminal < 0 or "Quick Play Deadline row" not in back[terminal:]:
            raise ValueError(f"cycle {cycle}: no menu return after the timeout")
        if last_state(back) not in (0xFFFFFFFF, 0):
            raise ValueError(f"cycle {cycle}: world still active on menu return")
        print(f"cycle {cycle}: normal timeout, results capture, menu return PASS ({start[-1]})")


def audit_routes(prefix, conversion):
    routes = re.findall(r"\b(\w+/\w+) (\d+) s ", conversion.read_text(encoding="utf-8"))
    if len(routes) != 12 or len({name.lower() for name, _ in routes}) != 12:
        raise ValueError("expected twelve distinct converted routes")
    for i, expected in enumerate(routes):
        files = [Path(f"{prefix}{i}-{phase}.txt") for phase in ("grid", "ten", "back")]
        grid, ten, back = (p.read_text(encoding="utf-8") for p in files)
        for phase, data in (("grid", grid), ("ten", ten)):
            starts = re.findall(r"\[modes\] start (\S+) limit (\d+)", data)
            if not starts or tuple(v.lower() for v in starts[-1]) != tuple(v.lower() for v in expected):
                raise ValueError(f"route {i}: incorrect {phase} route/limit")
            if last_state(data) != 6:
                raise ValueError(f"route {i}: {phase} is not active racing")
        gap = files[1].stat().st_mtime - files[0].stat().st_mtime
        if gap < 10:
            raise ValueError(f"route {i}: capture interval {gap:.2f} is below ten seconds")
        if last_state(back) != 0xFFFFFFFF or "world=00000000" not in back:
            raise ValueError(f"route {i}: world not cleared on menu return")
        if not files[1].with_suffix(".jpg").is_file() or not files[2].with_suffix(".jpg").is_file():
            raise ValueError(f"route {i}: missing ten-second/menu screenshots")
        print(f"route {i}: {expected[0]} {expected[1]} s, captures {gap:.1f} s apart, active then menu PASS")


def audit_onslaught(capture, rules):
    """Check real salvo snapshots against the readable KingWave profile.

    This checks logged runtime data, not screenshot contents or console parity.
    Use a complete filtered device log so overlapping excerpts cannot hide a
    skipped/duplicate wave. Short diagnostic races do not satisfy this audit.
    """
    text = capture.read_text(encoding="utf-8")
    profile = rules.read_text(encoding="utf-8")
    king = profile.split("/RaceSetup/Scoring/KingWave:", 1)[1].split("/RaceSetup/", 1)[0]
    awards = {int(i): float(n) for i, n in re.findall(r"'Points For Distance Pos (\d)' = ([\d.]+)", king)}
    if set(awards) != set(range(1, 9)) or any(n != int(n) for n in awards.values()):
        raise ValueError("missing/inexact eight-driver KingWave awards")
    count = re.search(r"'Num Waves To End Race' = ([\d.]+)", profile)
    if not count or float(count[1]) != 20:
        raise ValueError("the full device acceptance requires twenty waves")
    waves = list(re.finditer(
        r"\[modes\] Onslaught wave (\d+)/(\d+) seen ([0-9a-f]+) order ([0-7,]+) points ([0-9,]+)", text))
    if len(waves) != 20:
        raise ValueError(f"expected twenty actual salvo snapshots, got {len(waves)}")
    cumulative = [0] * 8
    for i, match in enumerate(waves, 1):
        order = list(map(int, match[4].split(",")))
        points = list(map(int, match[5].split(",")))
        if (int(match[1]), int(match[2]), int(match[3], 16)) != (i, 20, 255) or sorted(order) != list(range(8)):
            raise ValueError(f"wave {i}: sequence, count, driver coverage or order invalid")
        for rank, driver in enumerate(order, 1):
            cumulative[driver] += int(awards[rank])
        if points != cumulative:
            raise ValueError(f"wave {i}: cumulative awards disagree with KingWave")
        end = waves[i].start() if i < 20 else len(text)
        snapshot = re.search(r"scoring components ([0-9a-f]+) distances ([0-9.,-]+)", text[match.end():end])
        distances = list(map(float, snapshot[2].split(","))) if snapshot else []
        if not snapshot or int(snapshot[1], 16) != 255 or sorted(distances) != list(range(1, 9)):
            raise ValueError(f"wave {i}: eight native scoring/ranking outputs not observed")
        if sorted(range(8), key=lambda driver: (-distances[driver], driver)) != order:
            raise ValueError(f"wave {i}: award order disagrees with native distance ranks")
        print(f"wave {i}/20: all eight native ranks, authored cumulative awards PASS")
    tail = text[waves[-1].end():]
    if "Onslaught final scores applied ff, native finish after wave 20" not in tail:
        raise ValueError("no native finish after all final score outputs")
    terminal = tail.find("state=7 ")
    if terminal < 0 or "world=00000000" not in tail[terminal:] or last_state(tail) != 0xFFFFFFFF:
        raise ValueError("missing finish and subsequent cleared-world menu transition")
    print("20-wave native finish and cleared-world return PASS; inspect result/menu screenshots separately")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prefix", type=Path)
    parser.add_argument("--cycles", type=int, default=5)
    parser.add_argument("--routes", type=Path, help="audit twelve route captures against a conversion log")
    parser.add_argument("--onslaught", action="store_true", help="audit PREFIX as a complete filtered Onslaught log")
    parser.add_argument("--rules", type=Path, help="readable KingOfTheAir rules for the Onslaught audit")
    args = parser.parse_args()
    if args.onslaught:
        if args.routes or not args.rules:
            parser.error("--onslaught requires --rules and cannot accompany --routes")
        audit_onslaught(args.prefix, args.rules)
    elif args.routes:
        audit_routes(args.prefix, args.routes)
    else:
        audit(args.prefix, args.cycles)
