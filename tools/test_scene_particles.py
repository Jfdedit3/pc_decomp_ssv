"""Screen-space particles after upscaling. Run with python -B tools/test_scene_particles.py."""
import ast
from pathlib import Path
import re
import unittest


def load_hooks():
    # Keep this test independent of the PE reader and the lifting toolchain.
    path = Path(__file__).with_name('lift_splitsecond.py')
    tree = ast.parse(path.read_bytes())
    hooks = [n for n in tree.body if isinstance(n, ast.FunctionDef)
             and n.name in ('hook_scene', 'hook_screen_particles')]
    ns = {}
    exec(compile(ast.Module(hooks, type_ignores=[]), str(path), 'exec'), ns)
    return ns['hook_scene'], ns['hook_screen_particles']


hook_scene, hook_screen_particles = load_hooks()
LOOKUP = '    edi = MEM32(eax); /* 0x004B6134: mov edi, dword ptr [eax] */'
SOURCE = f"""void sub_004B6100(void) {{
    eax = MEM32(0xD62AD0);
{LOOKUP}
    PUSH32(esp, edi); /* 0x004B6140: push edi */
    PUSH32(esp, esi);
    RECOMP_CALL(sub_00793930);
    PUSH32(esp, ebx);
    PUSH32(esp, edi); /* 0x004B6157: push edi */
    RECOMP_CALL(sub_0050D700);
}}
"""


def rectangles(scene, picture, rect):
    # Decode the actual emitted loads and conditional assignment. The initial
    # edi points to GBuffer_RT. 00513B83 stores the bound target at display+1c.
    line = hook_scene(0, SOURCE).splitlines()[3]
    match = re.fullmatch(r'    \{ uint32_t target = MEM32\(MEM32\((0x\w+)\) \+ (0x\w+)\);'
                         r' if \(target\) edi = target; \}', line)
    display, offset = (int(value, 16) for value in match.groups())
    mem = {0xD57DA8: 0x1000, 0x101C: 0x2000 if picture else 0}
    for base, size in ((0x2000, picture), (0x3000, scene)):
        if size:
            mem[base + 0x4C], mem[base + 0x50] = size
    edi = mem[mem[display] + offset] or 0x3000
    # 0050D700 multiplies the normalized player rectangle by the target
    # dimensions. 004B6147 passes zero inset, so scissor uses both full edges.
    width, height = mem[edi + 0x4C], mem[edi + 0x50]
    x, y, w, h = (int(v * dim) for v, dim in zip(rect, (width, height) * 2))
    return (x, y, w, h), (x, y, x + w, y + h)


class SceneParticles(unittest.TestCase):
    def test_prepared_guest_when_available(self):
        source = Path(__file__).resolve().parents[1] / 'generated/splitsecond/functions_0036.c'
        if not source.is_file():
            self.skipTest('Generated sources unavailable')
        text = hook_scene(0, source.read_text(encoding='utf-8'))
        body = text.split('void sub_004B6100(void) {', 1)[1].split('\n}', 1)[0]
        self.assertEqual(body.count('if (target) edi = target;'), 1)
        at = body.index(LOOKUP)
        for token in ('if (target) edi = target;', '0x004B6140: push edi', '0x004B6142: call 0x793930',
                      '0x004B6157: push edi', '0x004B6158: call 0x50d700'):
            at = body.index(token, at) + len(token)

    def test_only_one_insertion_before_both_target_arguments(self):
        for nl in ('\n', '\r\n'):
            source = SOURCE.replace('\n', nl)
            out = hook_scene(0, source)
            self.assertEqual(hook_screen_particles(source), out)
            self.assertEqual(hook_scene(0, out), out)
            lines = out.splitlines(keepends=True)
            self.assertIn('if (target) edi = target;', lines.pop(3))
            self.assertEqual(''.join(lines), source)
        other = SOURCE.replace('004B6100', '004B6200')
        self.assertEqual(hook_scene(0, other), other)
        for broken in ('', LOOKUP + '\n' + LOOKUP):
            with self.assertRaises(ValueError):
                hook_scene(0, SOURCE.replace(LOOKUP, broken))

    def test_viewport_and_scissor(self):
        full = (2424, 1080)
        for scene in ((1936, 864), (2176, 968), full):
            for rect, vp, clip in (
                ((0, 0, 1, 1), (0, 0, 2424, 1080), (0, 0, 2424, 1080)),
                ((0, 0, .5, 1), (0, 0, 1212, 1080), (0, 0, 1212, 1080)),
                ((.5, 0, .5, 1), (1212, 0, 1212, 1080), (1212, 0, 2424, 1080)),
                ((0, 0, 1, .5), (0, 0, 2424, 540), (0, 0, 2424, 540)),
                ((0, .5, 1, .5), (0, 540, 2424, 540), (0, 540, 2424, 1080)),
            ):
                with self.subTest(scene=scene, player=rect):
                    self.assertEqual(rectangles(scene, full, rect), (vp, clip))
        old = (0, 0, 1936, 864)
        self.assertEqual(rectangles((1936, 864), None, (0, 0, 1, 1)), (old, old))


if __name__ == '__main__':
    unittest.main()
