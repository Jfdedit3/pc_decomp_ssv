"""Build the Split/Second launcher APK with the real library or an isolated JNI stub."""
import argparse
import hashlib
import importlib.util
import json
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
LAUNCHER = ROOT / 'android/launcher'
SDK = Path(os.environ.get('ANDROID_SDK_ROOT', Path.home() / 'AppData/Local/Android/Sdk'))
NDK = SDK / 'ndk/30.0.16248370'


def run(*args):
    subprocess.run([str(x) for x in args], cwd=ROOT, check=True)


def check_elf(path):
    data = path.read_bytes()
    if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<HH', data, 16) != (3, 183):
        raise ValueError('Expected an ARM64 shared library')
    offset = struct.unpack_from('<Q', data, 32)[0]
    size, count = struct.unpack_from('<HH', data, 54)
    loads = 0
    for i in range(count):
        kind, flags, pos, addr, phys, filesz, memsz, align = struct.unpack_from('<IIQQQQQQ', data, offset + i * size)
        if kind == 1:
            loads += 1
            if align < 16384 or (addr-pos) % 16384:
                raise ValueError('Native library does not support 16 KiB pages')
    if not loads:
        raise ValueError('Native library has no LOAD segments')


def build_texture_converter(folder):
    """The launcher's texture converter (android/texconv) with the launcher base's reader of stored ZIPs."""
    folder.mkdir()
    compiler = NDK/'toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'
    flags = ['--target=aarch64-linux-android26', '-O2', '-DNDEBUG', '-fPIC', '-fvisibility=hidden', '-ffunction-sections', '-Wall', '-Wextra']
    run(compiler, *flags, '-c', LAUNCHER/'native/zipmount.c', '-o', folder/'zipmount.o')
    objects = [folder/'zipmount.o']
    for name in ('sstexconv', 'sstexconv_jni'):
        objects.append(folder/(name+'.o'))
        run(compiler, '--driver-mode=g++', *flags, '-std=c++17', '-c', ROOT/'android/texconv'/(name+'.cpp'), '-o', objects[-1])
    library = folder/'libsstexconv.so'
    run(compiler, '--driver-mode=g++', '--target=aarch64-linux-android26', '-shared', '-static-libstdc++', '-Wl,--gc-sections', '-Wl,-s',
        '-Wl,--no-undefined', '-Wl,-z,max-page-size=16384', '-Wl,-soname,libsstexconv.so', *objects, '-o', library)
    check_elf(library)
    return library


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--library', type=Path, default=ROOT/'build/parallel-guest/libsplitsecond.so',
                        help='default: the --shared --parallel-guest-build library, which serves both positions of the parallel switch')
    parser.add_argument('--output', type=Path, default=ROOT/'build/splitsecond.apk')
    parser.add_argument('--full-images', action='store_true', help='retain all PE bytes for image audit or comparison')
    parser.add_argument('--build-tools', type=Path, default=SDK/'build-tools/37.0.0')
    parser.add_argument('--signing-config', type=Path,
                        help='explicit release signer (JSON); default: this port\'s own build/debug.keystore')
    args = parser.parse_args()
    tools = args.build_tools
    android = SDK/'platforms/android-37.2/android.jar'
    config = args.signing_config
    if config and not config.is_file():
        parser.error('Explicit signing configuration does not exist')
    machine = json.loads(config.read_text(encoding='utf-8')) if config else None
    # Players update over this key's signature: it is never generated anew.
    keystore = ROOT/'build/debug.keystore'
    if machine is None and not keystore.is_file():
        parser.error(f'missing signing key: {keystore}; restore it (a new key would not install over players\' APKs)')
    java = Path(machine['java_exe']).parent if machine else Path(os.environ.get('JAVA_HOME', 'C:/Portable/jdk-24.0.1'))/'bin'
    out = args.output.resolve(); out.parent.mkdir(parents=True, exist_ok=True)
    library = args.library.resolve()
    stub = not library.is_file()
    if stub:
        # Never put the stub where the native worker writes the real library.
        library = ROOT/'build/stub/libsplitsecond.so'; library.parent.mkdir(parents=True, exist_ok=True)
        run(NDK/'toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe', '--target=aarch64-linux-android26',
            '-shared', '-fPIC', '-Wl,-z,max-page-size=16384', '-Wl,-soname,libsplitsecond.so',
            ROOT/'android/stub/stub.c', '-llog', '-o', library)
    check_elf(library)
    if not stub:
        from library_receipt import validate
        try:
            validate(library, args.full_images)
        except ValueError as exc:
            parser.error(str(exc))
    module = importlib.util.spec_from_file_location('port_launcher', LAUNCHER/'tools/launcher.py')
    launcher = importlib.util.module_from_spec(module); module.loader.exec_module(launcher)
    run('python', LAUNCHER/'tools/icons.py', 'check', ROOT/'android/app/res')
    with tempfile.TemporaryDirectory(prefix='splitsecond-apk-',dir=out.parent) as temp:
        stage=Path(temp)
        prepared=launcher.prepare(ROOT/'android/port.json',ROOT/'android/app/AndroidManifest.xml',stage/'launcher')
        shutil.copytree(ROOT/'android/app/licenses', Path(prepared['assets'])/'licenses', dirs_exist_ok=True)
        if not stub:
            # The host maps the exact prepared PE data paired with the lifted code.
            images = Path(prepared['assets'])/'images'
            images.mkdir()
            included = set(re.findall(r'^\s*\{\s*"([^"]+)"',
                                     (ROOT/'generated/modules.inc').read_text(encoding='utf-8'), re.M))
            for entry in json.loads((ROOT/'config/modules.json').read_text(encoding='utf-8'))['modules']:
                if entry['file'] not in included:
                    continue
                image = ROOT/'generated/input'/entry['file']
                report = json.loads((ROOT/'generated'/entry['name']/'report.json').read_text(encoding='utf-8'))
                if hashlib.sha256(image.read_bytes()).hexdigest() != report['image_sha256']:
                    parser.error('Prepared image differs from generated code: '+entry['file'])
                if args.full_images:
                    sys.path.insert(0, str(ROOT/'tools'))
                    from pack_images import for_package
                    (images/entry['file']).write_bytes(for_package(image.read_bytes()))
            if not args.full_images:
                sys.path.insert(0, str(ROOT/'tools'))
                import pack_images
                try:
                    packed_images = pack_images.write(images, compiled_root=library.parent/'patched')
                except ValueError as exc:
                    parser.error(str(exc))
                for name, receipt in packed_images.items():
                    print('image', name, json.dumps(receipt))
            # Without them the game stops at its first shader compile (no compiler DLL on Android).
            if not any((ROOT/'config/boot-shaders').glob('*')):
                parser.error('config/boot-shaders is missing: it is not in git, copy it from a complete tree')
            run('python', '-X', 'utf8', '-B', ROOT/'tools/build_boot_shaders.py')
            cache = images/'shadercache'
            cache.mkdir()
            for bytecode in (ROOT/'build/boot-shaders').glob('*.bin'):
                shutil.copy2(bytecode, cache/bytecode.name)
            if not any(cache.iterdir()):
                parser.error('build/boot-shaders is empty')
        probe = launcher.build_probe(stage/'probe', 'org.splitsecond.port.launcher', ndk=NDK, api=26)
        run(NDK/'toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe', '--strip-unneeded', probe)
        check_elf(probe)
        converter = build_texture_converter(stage/'texconv')
        classes=stage/'classes';dex=stage/'dex';classes.mkdir();dex.mkdir()
        run(tools/'aapt2.exe','compile','--dir',ROOT/'android/app/res','-o',stage/'resources.zip')
        run(tools/'aapt2.exe','link','-I',android,'--manifest',prepared['manifest'],'-0','bin','-A',prepared['assets'],stage/'resources.zip','-o',stage/'base.apk')
        sources=sorted((ROOT/'android/app/src/org/splitsecond').rglob('*.java'))+[Path(p) for p in prepared['sources']]
        argfile=stage/'javac.args';argfile.write_text('\n'.join('"'+str(p).replace('\\','/')+'"' for p in sources),encoding='utf-8')
        run(java/'javac.exe','--release','8','-encoding','UTF-8','-cp',android,'-d',classes,'@'+str(argfile))
        argfile=stage/'d8.args';argfile.write_text('\n'.join(str(p).replace('\\','/') for p in classes.rglob('*.class')),encoding='utf-8')
        run(java/'java.exe','-cp',tools/'lib/d8.jar','com.android.tools.r8.D8','--lib',android,'--min-api','26','--output',dex,'@'+str(argfile))
        packed=stage/'libsplitsecond.so'
        llvm=NDK/'toolchains/llvm/prebuilt/windows-x86_64/bin'
        run(llvm/'llvm-strip.exe','--strip-unneeded','-o',packed,library)
        build_id=symbols=None
        if not stub:
            # Players' logs give offsets into the library. The next build overwrites the full one, so every package leaves its
            # function names (4 MB): llvm-symbolizer --obj=build/symbols/<build ID>.debug <offset>
            notes=subprocess.run([str(llvm/'llvm-readelf.exe'),'-n',str(packed)],check=True,capture_output=True,text=True).stdout
            build_id=re.search(r'Build ID: ([0-9a-f]{40})',notes)[1]
            symbols=ROOT/'build/symbols'/(build_id+'.debug');symbols.parent.mkdir(parents=True,exist_ok=True)
            run(llvm/'llvm-objcopy.exe','--only-keep-debug',library,symbols)
        unsigned=stage/'unsigned.apk';shutil.copy2(stage/'base.apk',unsigned)
        with zipfile.ZipFile(unsigned,'a',zipfile.ZIP_DEFLATED,compresslevel=9) as apk:
            apk.write(dex/'classes.dex','classes.dex');apk.write(packed,'lib/arm64-v8a/libsplitsecond.so')
            apk.write(probe,'lib/arm64-v8a/libportprobe.so')
            apk.write(converter,'lib/arm64-v8a/libsstexconv.so')
        run(tools/'zipalign.exe','-f','-P','16','4',unsigned,stage/'aligned.apk')
        signed=stage/'signed.apk'
        if machine:
            signer=machine['signer'];folder=Path(signer['dir']);sign=folder/signer['apksigner']
            import ssl
            certificate=folder/signer['cert']
            actual=hashlib.sha256(ssl.PEM_cert_to_DER_cert(certificate.read_text())).hexdigest()
            if actual.lower()!=signer['expected_cert_sha256'].lower():
                raise ValueError('Signing certificate SHA256 mismatch')
            run(java/'java.exe','-jar',sign,'sign','--key',folder/signer['key'],'--cert',certificate,'--out',signed,stage/'aligned.apk')
            verify=[java/'java.exe','-jar',sign,'verify','--verbose','--print-certs',signed]
        else:
            if not keystore.is_file():
                raise SystemExit(f'The signing key disappeared during packaging: {keystore}')
            sign=tools/'lib/apksigner.jar'
            run(java/'java.exe','-jar',sign,'sign','--ks',keystore,'--ks-key-alias','androiddebugkey','--ks-pass','pass:android','--key-pass','pass:android','--out',signed,stage/'aligned.apk')
            verify=[java/'java.exe','-jar',sign,'verify','--verbose','--print-certs',signed]
        run(*verify);run(tools/'zipalign.exe','-c','-P','16','4',signed)
        signed.replace(out)
    receipt=dict(apk=str(out),size=out.stat().st_size,sha256=hashlib.sha256(out.read_bytes()).hexdigest(),
                 library=str(library),build_id=build_id,symbols=str(symbols) if symbols else None,stub=stub,package='org.splitsecond.port',gameplay='NOT VERIFIED; do not start stub')
    out.with_suffix('.json').write_text(json.dumps(receipt,indent=2)+'\n')
    print(json.dumps(receipt,indent=2))

if __name__ == '__main__':
    main()
