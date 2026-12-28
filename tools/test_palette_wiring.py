"""Check the palette hooks in their production function bodies."""
from pathlib import Path
import re


def check(root):
    host = root / 'android/host'
    resource = (host / 'd3d9_resource.c').read_text()
    gl = (host / 'd3d9_gl.c').read_text()
    scene = (host / 'ss_scene.c').read_text()
    def body(source, name):
        match = re.search(r'\b' + name + r'\([^;]*?\)\s*\{', source)
        if not match:
            raise RuntimeError('missing function: ' + name)
        start = match.end()
        depth, end = 1, start
        while depth and end < len(source):
            depth += (source[end] == '{') - (source[end] == '}')
            end += 1
        return source[start:end-1]
    if 'palette_buffer_dirty(b);' not in body(resource, 'run_buffer_lock'):
        raise RuntimeError('buffer lock must invalidate palette ranges')
    if 'palette_' in body(resource, 'run_buffer_unlock'):
        raise RuntimeError('buffer unlock must not scan palette ranges')
    if not re.search(r'\bd3d_palette_race_end\(\);', body(scene, 'ss_scene_graph')):
        raise RuntimeError('race end must request palette summary')
    if 'd3d_palette_present(dev->frame);' not in body(gl, 'gl_present'):
        raise RuntimeError('Present must service palette summary')


if __name__ == '__main__':
    check(Path(__file__).resolve().parents[1])
    print('PASS: palette lock, unlock, race end and Present hooks')
