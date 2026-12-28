"""Fail if any matrix-palette shader in the game dumps is absent/misdescribed."""
import argparse
from pathlib import Path
from generate_palette_inputs import generate

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('dumps', nargs='*', type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
folders = args.dumps or [root/'original/shaders', root/'build/full-game-shaders', root/'build/full-game-inflated-shaders']
if not any(next(folder.glob('*.bin'), None) for folder in folders):
    raise SystemExit('shader dumps not found in ' + ', '.join(map(str, folders)))
actual = (root/'android/host/d3d9_palette_inputs.inc').read_text()
try:
    expected = generate(folders)
except (AssertionError, ValueError) as error:
    raise SystemExit(str(error)) from error
if expected.count('UINT64_C(') != 52 or expected.count('{ UINT64_C(0x589a931c98035b6b), 1, 0, 0 }') != 1:
    raise SystemExit('expected all 51 game matrix shaders and the captured TEXCOORD0.x shader')
if actual != expected:
    raise SystemExit('missing/stale palette shader input; run tools/generate_palette_inputs.py')
print('PASS: 51 game matrix shaders and one captured matrix shader match the input table')
deform = (root/'android/host/d3d9_deform_inputs.inc').read_text()
if deform != generate(folders, deform=True) or deform.count('UINT64_C(') != 69:
    raise SystemExit('missing/stale point input table; run tools/generate_palette_inputs.py --deform')
print('PASS: all 69 deformation shaders match the control point input table')
