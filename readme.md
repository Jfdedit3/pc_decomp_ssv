# pc_decomp_ssv

The PC version of Split/Second: Velocity on Android ARM64 through static x86 recompilation, with native
touch controls, a Direct3D 9 to OpenGL ES renderer and native AAudio sound.

**Current version: 0.3-dev.** This is an experimental port for sideloading. The original program and its
middleware are translated from x86 to C ahead of time and compiled with the Android NDK. A local Win32
compatibility host runs the original menus, races, power plays, sound and saves.

**No game files are included.** You need your own copy of the game.

## Supported game

The port is compatible with **Split/Second: Velocity, the European DVD release for PC**.

| Content | Support |
| --- | --- |
| Base game | Season, quick play, split screen and LAN races |
| DLC vehicles | Supported: the 11 add-on cars |
| DLC map Quarry | Supported, together with its Survival arena Minepit Park |
| Extra modes (experimental) | Deadline and Onslaught in quick play, Survival Race and Onslaught in split screen |

The launcher shows the Quarry add-on as a separate part of the game data and checks that its nine files are
complete. You can turn it off without losing progress. The extra modes require a separate ZIP archive.
Both add-ons are optional.

Languages: English, French, Italian, German, Spanish, Russian and Polish (the videos have no Polish speech).
Language support depends on the files in your copy.

## Features

- Three touch layouts. *Immersive* uses automatic acceleration, touch braking and tilt or screen-edge
  steering. *Classic* has movable buttons and a stick, arrows, a steering wheel or tilt. Adjust the size
  and opacity of each button, tap the brake while steering to drift, or double-tap the accelerator to
  keep it engaged after braking or drifting. *Arrows + auto gas* combines steering arrows with automatic
  acceleration and a brake pedal. Optional corner assistance adjusts to your car and speed.
- Gamepads with vibration. In split screen the gamepad drives player 2 and touch drives player 1.
- Frame rate limits from 30 to 60 FPS, plus 75, 90 and 120 FPS for solo races on compatible displays.
  The default is 60 FPS. The optional FPS counter can show a graph.
- Four quality levels, automatic or fixed 3D resolution, adjustable field of view, FXAA, sharpening
  and individual settings for shadows, motion blur and camera shake.
- Stereo sound by default, optional 5.1 output on supported devices and a legacy stereo mode.
- Game files from a folder or a ZIP archive. A stored (uncompressed) ZIP can be played without unpacking.
- LAN races between Android devices. Experimental online play through back-on-air is off by default.
- Offline cheats for power bars, race speed and unlocking content without replacing your save.

## Requirements

- Android 8.0 (API 26) or newer, ARM64
- OpenGL ES 3.x
- About 8.5 GB of free storage for the game data with the Quarry add-on

Earlier tests on Medium recorded about 60 FPS on a Pixel 10a and an average of 24-28 FPS on a warm
Redmi Note 8 Pro. Performance on a new build needs a fresh measurement.

## Install

1. Install the APK and open it.
2. Allow access to files when the launcher asks for it.
3. Choose the folder of your installed game, or a ZIP archive made from it. The game folder contains
   `data/`, `ssversion.ini`, `lang.ini` and `SplitSecond.params`.
4. Press **Play**.

To make a stored ZIP on a PC:

```powershell
python tools/make_game_data_zip.py --help
```

## Known limits

- Touch gas of player 1 may not respond in split screen on some tablets.
- When a guest leaves a LAN race through the pause menu, the race also ends for the host.
- LAN play with the original PC version has not been tested.
- *Very high* quality is too slow for most phones.
- Vulkan sources are present, but the package offers OpenGL ES only.

## Build

The OpenGL ES build uses the following Windows toolchain.

| Tool | Version or use |
| --- | --- |
| Python | 3.13 (64-bit) |
| Android NDK | 30.0.16248370 |
| Android SDK platform / build-tools | `android-37.2` / 37.0.0 |
| JDK | 24 (24.0.1 in the script default) |
| Git | For submodules, exports and patches |
| Windows HLSL compiler | `d3dcompiler_47.dll` for boot shaders |

```powershell
git clone --recurse-submodules https://github.com/phys-winner/pc_decomp_ssv
cd pc_decomp_ssv
```

Use an activated Python 3.13 virtual environment for the remaining commands. Keep its `python` first
on `PATH` because the packager starts Python subprocesses by name. Check where the imports resolve
in isolated mode, which excludes the user site and `PYTHONPATH`.

```powershell
python -m pip install -r requirements.txt
python -I -B -c "import capstone, pefile, psutil; print(capstone.__file__, pefile.__file__, psutil.__file__)"
```

Keep assertions enabled (unset `PYTHONOPTIMIZE`, omit `-O`). Set `ANDROID_SDK_ROOT` to the SDK root
and `JAVA_HOME` to the JDK root. Unset conflicting `ANDROID_NDK_HOME` and `ANDROID_NDK_ROOT` overrides.
The native build honors `ANDROID_NDK_HOME`, while packaging uses `ndk/30.0.16248370` under the SDK.

### Dependencies

The build checks pinned Git submodules. `tools/third_party.py` exports MojoShader and pcrecomp to
`build/third_party` and applies the patches there. `tools/fsr_shaders.py` reads the pinned FSR headers
directly from Git.

| Submodule | Used for | Patch |
| --- | --- | --- |
| [`third_party/mojoshader`](https://github.com/icculus/mojoshader) | Direct3D shader translation | `patches/mojoshader.patch` |
| [`third_party/pcrecomp`](https://github.com/sp00nznet/pcrecomp) | x86 to C lifter | `patches/pcrecomp.patch` |
| [`third_party/fidelityfx-fsr`](https://github.com/GPUOpen-Effects/FidelityFX-FSR) | FSR 1 upscaling | none |

The launcher has no repository of its own. Its source is included in `android/launcher`.

### Local inputs

**A fresh clone cannot build a playable APK by itself.** Keep these local inputs out of Git.

| Input | Content |
| --- | --- |
| `original/dump/SplitSecond.port.exe` | Prepared program image. This repository has no tool that produces it. |
| `original/modules/*.dll` | `fmodex.dll`, `fmod_event.dll` and `binkw32.dll` |
| `config/boot-shaders/*.req` | All 39 recorded boot shader requests for the current game build |
| `android/host/program_pack.bin` | GPU programs prepared before a race, made by `tools/program_pack/generate.py` |
| `android/host/cdr_shader_library.inc` | Converted game shaders, made by `tools/build_shaderlib.py` |
| `android/host/ss_havok_mopp.h` | Translated Havok collision routine with a faster cache. This repository has no tool that produces it. |
| `build/debug.keystore` | Existing private key for default signing. Restore the original key for compatible updates. Never regenerate or commit it. |

`config/modules.json` pins the sizes and SHA-256 hashes of the images. The stock build uses native
D3DX9 and skips `d3dx9_42.dll`. The lifter can warn and skip a missing file. Stop if any of the four
required inputs is missing or mismatched. Keep the default gameplay profile
`config/splitsecond-race-v2.profdata` paired with `config/splitsecond-race-v2-profile.json`.

### Offline program pack refresh

After changes to the shader texts, refresh the existing pack before compiling the library.
This requires the private bytecode cache from `tools/program_pack/generate.py` in `build/gfx-pack`
(`vs_<key>.bin` and `ps_<key>.bin`, with 16 lowercase hex digits per key), the prepared
`build/third_party/mojoshader` tree and Visual Studio 2022 Build Tools with x64 C++ and the Windows SDK.
Check the `VCVARS` path to `vcvars64.bat` in `generate.py`. A pack alone cannot recreate the cache.

`tools/program_pack/refresh.py` takes `--work` pointing to that cache. Specify a separate `--output`
to protect the input pack. Missing stages normally stop the refresh. Use `--keep-unavailable` only
for a verified set of unavailable records. Check the exact keys, order, groups, attributes and shader
texts before accepting a refreshed pack. Verify runtime shader behavior independently.

### Steps

Run from the repository root. Full builds and packaging require independent approval of the source and
build procedure. Stop on any failed check. Keep sources, generated files and shader inputs fixed
between compilation and packaging.

1. Run `python tools/lift_splitsecond.py`. Check that `generated/modules.inc`, the reports and
   `generated/input/` cover all four images from this lift.
2. Run `python tools/build_android.py --shared --parallel-guest-build --jobs 4`. Keep the fresh
   `build/parallel-guest/libsplitsecond.so`, its `libsplitsecond.json` receipt and the matching
   `patched/` sources together. The packager checks the library, source and compiled source hashes.
3. Run `python -X utf8 -B tools/build_apk.py` only with the verified library and existing signing key.
   The packager calls `tools/build_boot_shaders.py` and copies every `.bin` in `build/boot-shaders/`.
   Require exactly 39 outputs with stems matching the 39 requests and hashes matching `receipt.json`.
   A nonempty directory alone can hide missing or stale shaders.
4. Check `build/splitsecond.json` for `"stub": false` and the matching build ID. If the library is missing,
   the script packages a launcher stub. Do not launch it. Keep the unstripped library, symbols and receipts
   for each build. Signing `build/splitsecond.apk` does not verify gameplay.

For a new lift, run a separate image audit with `--image-audit` on the native build and `--full-images`
on packaging. Preserve each variant before building the next. Check the audit logs with
`python tools/pack_images.py --audit LOG` before accepting reduced images.

## Repository layout

| Path | Content |
| --- | --- |
| `android/app` | Android activity, touch controls, settings |
| `android/host` | Win32, Direct3D 9, audio, input and network host |
| `android/launcher` | Launcher |
| `android/runtime` | Runtime of the recompiled code |
| `android/texconv` | Texture converter |
| `config` | Pinned modules, function catalogue, gameplay profiles for the compiler |
| `patches`, `third_party` | Upstream submodules and the changes to them |
| `tools` | Lifter, build scripts and checks |

## License

Experimental online play is ported from [back-on-air](https://github.com/xenophobentx/back-on-air) by xenophobentx (MIT). It is off by default.

Project-authored code and documentation are licensed under the **GNU General Public License, version 3 or
(at your option) any later version** (`GPL-3.0-or-later`); see [`LICENSE`](LICENSE). It is a strong copyleft
license: if you distribute a modified version, you must provide its source under the same terms.

Third-party components keep their own licenses; see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
The smooth slow motion and the graphics fixes and options are adapted from
[back-on-air](https://github.com/xenophobentx/back-on-air) by xenophobentx (MIT). See THIRD_PARTY_NOTICES.md.
The GPL does not cover Split/Second, its middleware, its resources or code translated from the original
binaries. A built APK contains translated program code and prepared program images; the rights to them remain
with their holders.

This is an unofficial project. It is not affiliated with Disney Interactive Studios or Black Rock Studio.
