# Third-party notices

Project-authored code and documentation are GPL-3.0-or-later. The components below keep their original terms.
This file grants no rights to original game code or data.

| Component | Revision | License | Location |
| --- | --- | --- | --- |
| [MojoShader](https://github.com/icculus/mojoshader) | `cf2661bcb55d9a8732e86f79922592d7efdf5383`, changed by `patches/mojoshader.patch` | Zlib | submodule `third_party/mojoshader`, `LICENSE.txt` |
| [pcrecomp](https://github.com/sp00nznet/pcrecomp) | `904ac3129d0c9d05efbeec19a1dce6abbe7f5d26`, changed by `patches/pcrecomp.patch` | MIT | submodule `third_party/pcrecomp`, `LICENSE`; `android/host/recomp_types.h` is an adapted copy of its runtime header |
| [FidelityFX FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) | `a21ffb8f6c13233ba336352bdff293894c706575`; three literals are changed when the GLES program is generated | MIT, copyright (c) 2021 Advanced Micro Devices, Inc. | submodule `third_party/fidelityfx-fsr`, `license.txt` |
| [dlmalloc](https://gee.cs.oswego.edu/pub/misc/malloc.c) | 2.8.6 | MIT-0, copyright 2023 Doug Lea | `android/host/dlmalloc_malloc.c`, notice in the file; upstream has no git repository |

The build tools use the Python packages [capstone](https://www.capstone-engine.org/) (BSD-3-Clause) and
[pefile](https://github.com/erocarrera/pefile) (MIT). They are not part of the APK.

FMOD Ex, Bink, Havok, Quazal Net-Z and Scaleform GFx are parts of the original game. They are neither
included in this repository nor licensed by it.
