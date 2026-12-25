# pc_decomp_ssv

The PC version of Split/Second: Velocity on Android ARM64 through static x86 recompilation, with native
touch controls, a Direct3D 9 to OpenGL ES renderer and native AAudio sound.

**Current version: 0.1-dev.** This is an experimental port for sideloading. The original program and its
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

The launcher shows the Quarry add-on as a separate part of the game data and checks that its nine files are
complete. The base game starts without them.

Languages: English, French, Italian, German, Spanish, Russian and Polish (the videos have no Polish speech).
Language support depends on the files in your copy.

## Features

- Two touch layouts. *Immersive* has no buttons: gas is automatic, a touch brakes, and you steer by tilting
  the phone or with the edges of the screen, with adjustable brake help before corners. *Classic* has movable
  buttons and a stick, arrows, a steering wheel or tilt.
- Gamepads with vibration. In split screen the gamepad drives player 2 and touch drives player 1.
- Frame rate limit from 30 (as in the original) to 60, four quality levels, automatic or fixed 3D resolution,
  adjustable field of view and picture shape.
- Game files from a folder or a ZIP archive. A stored (uncompressed) ZIP can be played without unpacking.
- LAN races between Android devices.
- Options to skip the intro movies, install a 100% save, keep the power bars full or change the race speed.

## Requirements

- Android 8.0 (API 26) or newer, ARM64
- OpenGL ES 3.x
- About 8.5 GB of free storage for the game data with the Quarry add-on

Measured on Medium, the default quality: a Pixel 10a holds about 60 FPS; a warm Redmi Note 8 Pro averages
24-28 FPS.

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

The build scripts are written for Windows. They were used with:

| Tool | Version |
| --- | --- |
| Python | 3.13 |
| Android NDK | 30.0.16248370 |
| Android SDK platform / build-tools | `android-37.2` / 37.0.0 |
| JDK | 24 |
| Git | any current version (it also applies the patches) |

```powershell
git clone --recurse-submodules https://github.com/phys-winner/pc_decomp_ssv
cd pc_decomp_ssv
python -m pip install -r requirements.txt
```

### Dependencies

External code comes from git submodules at pinned commits. The submodules stay unmodified:
`tools/third_party.py` exports them to `build/third_party` and applies the changes from `patches/` there.

| Submodule | Used for | Patch |
| --- | --- | --- |
| [`third_party/mojoshader`](https://github.com/icculus/mojoshader) | Direct3D shader translation | `patches/mojoshader.patch` |
| [`third_party/pcrecomp`](https://github.com/sp00nznet/pcrecomp) | x86 to C lifter | `patches/pcrecomp.patch` |
| [`third_party/fidelityfx-fsr`](https://github.com/GPUOpen-Effects/FidelityFX-FSR) | FSR 1 upscaling | none |

The launcher has no repository of its own. Its source is included in `android/launcher`.

### Local inputs

**A fresh clone cannot build a playable APK by itself.** These inputs contain original program code or data
and are therefore not published:

| Input | Content |
| --- | --- |
| `original/dump/SplitSecond.port.exe` | Prepared program image. This repository has no tool that produces it. |
| `original/modules/*.dll` | `fmodex.dll`, `fmod_event.dll`, `binkw32.dll`, `d3dx9_42.dll` of the game |
| `config/boot-shaders/*.req` | Shader requests recorded from the game; optional |
| `android/host/program_pack.bin` | GPU programs prepared before a race, made by `tools/program_pack/generate.py` |
| `android/host/cdr_shader_library.inc` | Converted game shaders, made by `tools/build_shaderlib.py` |
| `android/host/cdr_vk_boot.inc` | Converted game shaders for Vulkan, made by `tools/build_vk_boot_shaders.py` |
| `android/host/ss_havok_mopp.h` | Translated Havok collision routine with a faster cache. This repository has no tool that produces it. |
| `build/debug.keystore` | Your own signing key (alias `androiddebugkey`, password `android`) |

`config/modules.json` pins the size and SHA-256 of the program image and the DLLs. The lifter refuses other files.

### Steps

```powershell
python tools/lift_splitsecond.py
python tools/build_android.py --shared --parallel-guest-build --jobs 4
python -X utf8 -B tools/build_apk.py
```

1. The lifter writes C code to `generated/`.
2. The second step compiles it with the host to `build/parallel-guest/libsplitsecond.so`.
3. The last step builds the launcher, packages and signs `build/splitsecond.apk`.

Unset `ANDROID_NDK_HOME` and `ANDROID_NDK_ROOT` if they point to another NDK version. Set `ANDROID_SDK_ROOT`
and `JAVA_HOME` if the tools are not in their default folders. Without the native library, `build_apk.py`
packages a stub: its launcher opens, but the game does not run.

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

Project-authored code and documentation are licensed under the **GNU General Public License, version 3 or
(at your option) any later version** (`GPL-3.0-or-later`); see [`LICENSE`](LICENSE). It is a strong copyleft
license: if you distribute a modified version, you must provide its source under the same terms.

Third-party components keep their own licenses; see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
The GPL does not cover Split/Second, its middleware, its resources or code translated from the original
binaries. A built APK contains translated program code and prepared program images; the rights to them remain
with their holders.

This is an unofficial project. It is not affiliated with Disney Interactive Studios or Black Rock Studio.
