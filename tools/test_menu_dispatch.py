"""Inspect the real dispatch hook. --native OUT builds and runs a host fixture
only when expressly requested. Use an unused executable path. Pass --baseline
to use the original I frame and uninstrumented dispatcher against the same tests.
"""
import argparse
import ast
from pathlib import Path
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from menu_dispatch import instrument_menu_dispatch, OWNERS

BODIES = {18: '44E940 44FF40', 20: '4579F0', 21: '45DB40 45DB60 45DBE0 45DC20 45DC60 45DCA0',
          24: '46D490 46D150', 25: '46F700', 26: '47A290 47B2B0',
          27: '47C1E0 47D290 47C150 47B4B0', 28: '485390 485410',
          29: '485D20 4867D0 486E60', 276: '8AB500'}


def body(src, name):
    head = 'void sub_' + name + '(void) {'
    assert src.count(head) == 1, name
    return head + src.split(head)[1].split('\n}')[0] + '\n}\n'


def inspect(game):
    build = ast.parse((HERE / 'build_android.py').read_bytes())
    fn = next(n for n in ast.walk(build) if isinstance(n, ast.FunctionDef) and n.name == 'compile_one')
    branch, = [n for n in ast.walk(fn) if isinstance(n, ast.If)
               and ast.unparse(n.test) == "source.name == 'functions_0019.c'"]
    assert ast.unparse(branch.body[0]) == 'transformed = menu_dispatch.instrument_menu_dispatch(transformed)'
    running, = [n for n in build.body if isinstance(n, ast.Assign) and ast.unparse(n.targets[0]) == 'RUNNING']
    assert 'menu_dispatch.__file__' in ast.unparse(running.value)
    assert ast.unparse(branch.body[1]) == 'stale_profile = True'
    calls = {ast.unparse(n.func): n.lineno for n in ast.walk(fn) if isinstance(n, ast.Call)}
    assert calls['hook_pad_labels'] < branch.lineno < calls['settings_pipeline.prepare'] < calls['settings_hooks']
    assert calls['settings_hooks'] < calls['settings_plan.observe']
    sys.path.insert(1, str(game.parents[1] / 'tools'))
    import guest_address
    import settings_qa_contract as qa
    raw = (game / 'functions_0019.c').read_bytes().replace(b'\r\n', b'\n')
    for nl in (b'\n', b'\r\n'):
        data = raw.replace(b'\n', nl)
        hooked = instrument_menu_dispatch(data)
        original = qa.observe('splitsecond', 'functions_0019.c', data)
        changed = qa.observe('splitsecond', 'functions_0019.c', hooked)
        assert [r.site for r in original.reads] == [r.site for r in changed.reads]
        assert original.progress == changed.progress
        facts = dict(all={0x4D6150, 0x44FF40}, bodies=set(), jumps={}, never=set(),
                     **{'in': set(), 'out': set()})
        for text in (hooked, guest_address.fold(hooked), guest_address.fold(hooked, facts)):
            for owner in OWNERS:
                block = body(text.decode().replace('\r\n', '\n'), owner.decode())
                points = ['sub_004D6150', '0x00454F53:', 'goto L_00454FD8;', 'sub_0044FF40',
                          '0x00454FC8:', 'L_00454FCA:', 'ss_ui_dispatch_begin(ui_screen);',
                          'eax = ui_screen;', '0x00454FCA:', 'L_00454FD8:',
                          '0x00454FD8:', 'L_00454FDA:', 'ss_ui_dispatch_end();', 'sub_00451350',
                          'ss_ui_dispatch_updated();', '0x00454FED:']
                offsets = [block.index(point) for point in points]
                assert offsets == sorted(offsets)
                assert block.count('ss_ui_dispatch_') == 3
        for bad in [hooked, data + data] + [data.replace(p, b'MISSING', 1) for p in
                    [b'0x00454FC8:', b'L_00454FCA:', b'L_00454FDA:', b'RECOMP_ICALL(edx); /* 0x00454FD8:',
                     b'0x00454FE8:', b'0x00454FED:',
                     b'void sub_00454DE0(', b'void sub_00454E41(', b'void sub_00454E49(']]:
            try:
                instrument_menu_dispatch(bad)
            except ValueError:
                continue
            raise AssertionError('accepted damaged dispatch')
    print('hook: three real owners in LF/CRLF raw, folded and folded with fixture flags, QA sites preserved, 22 negative controls')
    return raw


def fixture(root, game, raw, baseline):
    host = (root / 'android/host/ss_ui_touch.c').read_text(encoding='utf-8')
    java = (root / 'android/app/src/org/splitsecond/port/TouchMenuController.java').read_text(encoding='utf-8')
    if not baseline:
        assert java.index('ACTION_POINTER_DOWN') < java.index('getHistoricalX') < java.index('forward(UP')
        assert java.index('nativeUiTouch(5') < java.index('forward(DOWN')
    # Preserve the event ingress including JNI scaling. Replace only platform
    # headers, unrelated settings/pause dependencies and JNI string handling.
    host = host[host.index('extern int void_net_session_active'):host.index('UI_JNI(void, nativeUiTouchSize)')]
    host = host.replace('#include "ss_ui_settings.inc"', '').replace('#include "ss_ui_pause.inc"', '')
    assert all(x in host for x in ('ss_ui_frame(', 'menu_pick(', 'finger_event(', 'swipe_setup(', 'ss_ui_touch_event('))
    import settings_qa_contract as qa
    cheats = (game.parents[1] / 'android/host/port_cheats.c').read_text(encoding='utf-8')
    cheats = cheats[cheats.index('static atomic_int speed_percent'):]
    handlers = []
    for unit, names in BODIES.items():
        path = game / f'functions_{unit:04}.c'
        src = path.read_text(encoding='utf-8')
        if unit == 29:
            src = qa.project('splitsecond', path.name, src.encode()).output.decode()
            assert body(src, '004867D0').count('ss_port_qa_value(6)') == 1
        for name in names.split():
            fn = body(src, '00' + name)
            if name == '47C1E0':
                # Both 44E940 reads, the permission call and the actual
                # 8AB500 write are real. Stop before constructing the next screen.
                assert fn.count('RECOMP_CALL(sub_0044E940);') == 2
                accept = 'RECOMP_CALL(sub_008AB500); /* 0x0047C3C7: call 0x8ab500 */\n    RECOMP_FLAGS_IN();'
                assert fn.count(accept) == 1
                fn = fn.replace(accept, accept + '\n    goto L_0047C8EA;')
            if name == '47B4B0':
                # Observe the actual mapped record after the load, before the board guard.
                store = 'MEM32(esp + 0xC) = esi; /* 0x0047B51B:'
                assert fn.count(store) == 1
                fn = fn.replace(store, store.replace('; /*', '; detail = esi; /*'))
            handlers.append(fn)
    if baseline:
        dispatcher = raw.decode()
    elif root.resolve() == HERE.parent or (root / 'tools/menu_dispatch.py').read_bytes() == (HERE / 'menu_dispatch.py').read_bytes():
        dispatcher = instrument_menu_dispatch(raw).decode()
    else:
        # The frozen g112 and g113 helper has no post-update callback.
        import hashlib, runpy
        helper = root / 'tools/menu_dispatch.py'
        assert hashlib.sha256(helper.read_bytes()).hexdigest() == '74f52992978530883641bdc1cfe06d8fa432f094e8a0fb75459a02b0a83c0e2a'
        dispatcher = runpy.run_path(str(helper))['instrument_menu_dispatch'](raw).decode()
    g41 = (game / 'functions_0041.c').read_text(encoding='utf-8')
    frame = 'RECOMP_REGS_OUT(); ss_ui_frame(esi); RECOMP_REGS_IN();'
    assert g41.count(frame) == 2
    exits = []
    for i, (start, end) in enumerate([('004D61B0', '004D61B6'), ('004D6559', '004D655F')]):
        tail = g41.split(f'\nL_{start}:\n')[1].split(f' /* 0x{end}: ret 4 */')[0]
        assert tail.count(frame) == 1 and tail.count('POP32_VAL') == 4 and tail.endswith('return; }')
        exits.append(f'static void exit{i}(void) {{\n{tail}\n}}\n')
    tails = []
    for index, owner in enumerate(OWNERS):
        block = body(dispatcher, owner.decode())
        start = block.index('/* cmp MEM8(0xD0A244), 0 */')
        tail = block[start:block.index('    ecx = MEM32(0xD584A4); /* 0x00454FED:')]
        assert tail.count('RECOMP_CALL(sub_00451350)') == 1
        # Include the common exit even for disabled, refused and flat dispatch.
        tails.append(f'static void tail{index}(void) {{ uint32_t _flag_a, _flag_b, _flag_k, _cf;\n' +
                     tail + '    (void)0;\n}\n')
    parts = dict(HOST=host, CHEATS=cheats, HANDLERS='\n'.join(handlers), TAILS='\n'.join(tails), FRAME='\n'.join(exits))
    source = (HERE / 'menu_dispatch_fixture.c.in').read_text(encoding='utf-8')
    for name, value in parts.items():
        assert source.count('@' + name + '@') == 1
        source = source.replace('@' + name + '@', value)
    assert not re.search('@[A-Z]+@', source)
    for block in handlers + tails:
        assert set(re.findall(r'goto (L_\w+)', block)) <= set(re.findall(r'^(L_\w+):', block, re.M))
    print('host and JNI ingress, 2 frame exits, 3 dispatcher tails,', len(handlers), 'lifted functions bound. Native execution requires --native.')
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('integration', type=Path)
    version = parser.add_mutually_exclusive_group()
    version.add_argument('--baseline', action='store_true')
    version.add_argument('--host-root', type=Path, help='previous instrumented host and controller')
    parser.add_argument('--packets', type=Path, help='producer samples from test_menu_motion.py')
    parser.add_argument('--native', type=Path)
    parser.add_argument('--cc', default='clang')
    parser.add_argument('--ndk-bin', type=Path, help='Windows x64 freestanding clang/ld.lld directory')
    args = parser.parse_args()
    if not __debug__:
        raise RuntimeError('assertions required')
    game = args.integration.resolve() / 'generated/splitsecond'
    raw = inspect(game)
    text = fixture(args.integration if args.baseline else args.host_root or HERE.parent, game, raw, args.baseline)
    if args.packets:
        import json
        groups = json.loads(args.packets.read_text())
        assert list(groups) == ['diagonal', 'exact', 'history', 'two', 'cancel', 'fast', 'pair', 'loss', 'resume0', 'resume1']
        defs = ['#define PRODUCER_INPUT 1']
        for name, samples in groups.items():
            assert 0 <= len(samples) < 16 and (samples or name == 'loss')
            data = ','.join('{%d,%sf,%sf,%d}' % (int(a), float(x).hex(), float(y).hex(), int(ms))
                            for a,x,y,ms in samples)
            if name == 'loss':
                defs.append('#define LOSS_SIZE ' + str(len(samples)))
                if not data:
                    data = '{0}'  # no samples when the old activity sends nothing
            defs.append('static const sample j_' + name + '[]={' + data + '};')
        text = text.replace('/* producer samples */', '\n'.join(defs))
    import hashlib
    print('fixture SHA256', hashlib.sha256(text.encode()).hexdigest(), flush=True)
    if args.native:
        out = args.native.resolve()
        if out.exists() or out.is_symlink() or out.suffix.lower() != '.exe':
            raise ValueError('supply a new .exe path')
        if args.ndk_bin:
            obj = out.with_suffix('.obj')
            if obj.exists() or obj.is_symlink() or sys.platform != 'win32':
                raise ValueError('Windows only, supply a new object path')
            subprocess.run([str(args.ndk_bin / 'clang.exe'), '--target=x86_64-pc-windows-msvc',
                            '-std=c11', '-ffreestanding', '-DFIXTURE_FREESTANDING',
                            '-fno-math-errno', '-fno-strict-aliasing', '-mno-stack-arg-probe',
                            '-msse4.1', '-O1', '-x', 'c', '-c', '-', '-o', str(obj)],
                           input=text.encode(), check=True, timeout=90)
            subprocess.run([str(args.ndk_bin / 'ld.lld.exe'), '-flavor', 'link',
                            '/subsystem:console', '/nodefaultlib', '/entry:main', '/threads:1', '/out:' + str(out),
                            str(obj)], check=True, timeout=45)
        else:
            args_cc = [args.cc, '-std=c11', '-O0', '-fno-strict-aliasing', '-x', 'c', '-', '-o', str(out)]
            if sys.platform != 'win32':
                args_cc.append('-lm')
            subprocess.run(args_cc, input=text.encode(), check=True, timeout=90)
        result = subprocess.run([str(out)], timeout=90)
        if result.returncode:
            line = result.returncode & 65535
            if result.returncode < 0 or result.returncode >> 29:
                result.check_returncode()  # A trap or other crash is never a semantic red.
            labels = 'schedules controls overlap speed leaderboard content transitions popup producer pending lifecycle event safe_back'.split()
            print('failed groups', [name for i,name in enumerate(labels) if result.returncode & (65536<<i)])
            if 0 < line <= len(text.splitlines()):
                print('first failing assertion', line, text.splitlines()[line - 1])
            result.check_returncode()
        print('native dispatch fixture passed')


if __name__ == '__main__':
    main()
