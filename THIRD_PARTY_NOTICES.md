# Third-party notices

Project-authored code and documentation are GPL-3.0-or-later. The components below keep their original terms.
This file grants no rights to original game code or data.

| Component | Revision | License | Location |
| --- | --- | --- | --- |
| [MojoShader](https://github.com/icculus/mojoshader) | `cf2661bcb55d9a8732e86f79922592d7efdf5383`, changed by `patches/mojoshader.patch` | Zlib | submodule `third_party/mojoshader`, `LICENSE.txt` |
| [pcrecomp](https://github.com/sp00nznet/pcrecomp) | `904ac3129d0c9d05efbeec19a1dce6abbe7f5d26`, changed by `patches/pcrecomp.patch` | MIT | submodule `third_party/pcrecomp`, `LICENSE`; `android/host/recomp_types.h` is an adapted copy of its runtime header |
| [FidelityFX FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) | `a21ffb8f6c13233ba336352bdff293894c706575`; three literals are changed when the GLES program is generated | MIT, copyright (c) 2021 Advanced Micro Devices, Inc. | submodule `third_party/fidelityfx-fsr`, `license.txt` |
| [dlmalloc](https://gee.cs.oswego.edu/pub/misc/malloc.c) | 2.8.6 | MIT-0, copyright 2023 Doug Lea | `android/host/dlmalloc_malloc.c`, notice in the file; upstream has no git repository |
| [back-on-air](https://github.com/xenophobentx/back-on-air) | `02f2ede5ff9fe3cacee9b58a8b7f9870aa952267` (1.0.6), adapted for this port | MIT, copyright (c) 2026 xenophobentx | `tools/fps_hooks.py` and files in `android/host/` including `fps_unlock.c`, `fps_time.h`, `ss_boa.c`, `streak_rebuild.c`, GLES picture helpers, `ss_online.c`, `ss_relay.c` and `ss_relay_core.h`. See license below. |

The build tools use the Python packages [capstone](https://www.capstone-engine.org/) (BSD-3-Clause) and
[pefile](https://github.com/erocarrera/pefile) (MIT). They are not part of the APK.

FMOD Ex, Bink, Havok, Quazal Net-Z and Scaleform GFx are parts of the original game. They are neither
included in this repository nor licensed by it.

## back-on-air

MIT License

Copyright (c) 2026 xenophobentx

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

Some addresses of game settings were first found by [Glimpse-Fix](https://github.com/frankyfife/glimpse_fix) (frankyfife, GPL-3.0); no code of it is used.
