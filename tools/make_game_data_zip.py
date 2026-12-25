"""Pack the player's own game files into one stored (uncompressed) ZIP the launcher can install or play in place.

python -I tools/make_game_data_zip.py --game "C:/Games/Split Second" --out build/game-data

Name: split-second-game-data-md5_<md5 of the finished file>.zip (the launcher checks the sum from the name).
The archive holds game files: it stays outside the repository and the APK.
"""
import argparse, concurrent.futures, hashlib, os, shutil, sys, time, zipfile
from pathlib import Path

PREFIX = 'split-second-game-data-md5_'
# Made on this PC, not part of the game: IDA databases, links, media marker, our copy of SplitSecond.params.
SKIP_SUFFIX = ('.i64', '.id0', '.id1', '.id2', '.nam', '.til', '.lnk', '.log', '.tmp')
SKIP_NAME = ('.nomedia', 'splitsecond.params.orig')
REQUIRED = ('data', 'SplitSecond.params', 'lang.ini', 'ssversion.ini')


def collect(game):
    files, skipped = {}, []
    for p in game.rglob('*'):
        if not p.is_file(): continue
        rel = p.relative_to(game).as_posix()
        if p.suffix.lower() in SKIP_SUFFIX or rel.lower() in SKIP_NAME: skipped.append(rel); continue
        files[rel] = p
    if len({r.lower() for r in files}) != len(files): sys.exit('two names differ only in case')
    tops = {r.split('/')[0] for r in files}
    missing = [n for n in REQUIRED if n not in tops]
    if missing: sys.exit('not a complete game folder, missing: %s' % missing)
    print('files', len(files), 'skipped', skipped, flush=True)
    return files


def md5_of(path):
    with open(path, 'rb') as f: return hashlib.file_digest(f, 'md5').hexdigest()


def verify(path, files):
    with zipfile.ZipFile(path) as z:
        infos = {i.filename: i for i in z.infolist()}
        if set(infos) != set(files): return 'the list of files differs'
        for name, i in infos.items():
            if i.compress_type != zipfile.ZIP_STORED or i.compress_size != i.file_size: return 'compressed: ' + name
            if i.file_size != files[name].stat().st_size: return 'size differs: ' + name
        bad = z.testzip()
        return 'CRC differs: ' + bad if bad else ''


def main():
    a = argparse.ArgumentParser()
    for k in ('--game', '--out'): a.add_argument(k, type=Path, required=True)
    a = a.parse_args()
    t = time.time(); files = collect(a.game); a.out.mkdir(parents=True, exist_ok=True)
    need = sum(p.stat().st_size for p in files.values())
    if shutil.disk_usage(a.out).free < need + (5 << 30): sys.exit('less than 5 GB would stay free on the disk')
    part = a.out / (PREFIX + 'part.tmp')
    with zipfile.ZipFile(part, 'w', zipfile.ZIP_STORED, allowZip64=True) as z:
        for rel in sorted(files, key=str.lower):
            with open(files[rel], 'rb') as src, z.open(zipfile.ZipInfo.from_file(files[rel], rel), 'w') as dst:
                shutil.copyfileobj(src, dst, 8 << 20)
    print('packed %.0f s' % (time.time() - t), flush=True)
    with concurrent.futures.ThreadPoolExecutor() as ex:
        md5, bad = ex.submit(md5_of, part), ex.submit(verify, part, files)
        md5, bad = md5.result(), bad.result()
    if bad: sys.exit('archive is not right: ' + bad)
    out = a.out / ('%s%s.zip' % (PREFIX, md5))
    os.replace(part, out)
    print('verified: %d files, all stored, all CRCs right, %d bytes, %.0f s' % (len(files), out.stat().st_size, time.time() - t))
    print(out)


if __name__ == '__main__':
    main()
