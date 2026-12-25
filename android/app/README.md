# Split/Second launcher skeleton

The Java racing overlay and settings are adapted from the read-only Crashday reference.
All 15 applicable Additional Settings rows and their defaults are retained: Steering,
Tilt sensitivity, Calibrate tilt, Edit touch controls, Instant digital steering,
On-screen controls, UI scale, 3D scale, Upscaling / AA, World aspect ratio, Language,
Gesture help, Steering sensitivity, Controller vibration and Device vibration.
The touch editor retains opacity 0.6, floating steering on, layouts, positions, scale,
stretch and visibility. Only Minigun cruise control is dropped; its runtime flag is
forced off. Native calls retain template bindings with TODO(P6) rebind comments.
Workshop tools and Crashday-specific renderer warnings and texture conversion are not
exposed. The copied texture backend remains reference scaffolding, not an ARK converter.

The local shared-launcher snapshot adds optional-part readiness and an applyOption hook.
GameLanguage updates only an existing LANG line using an atomic same-directory replace;
all unrelated bytes remain intact. Missing or duplicate LANG lines fail without edits.
Both launcher and in-game language choices use this writer. The default keeps the
file's LANG value; explicit choices cover English (1), French (2), Italian (3), German
(4), Spanish (5), Russian (6), and Polish (7). Dutch has no dictionary in this copy.
Run `python -X utf8 android/app/test_game_language.py` and
`python -X utf8 android/app/test_port_actions.py`.

The save action validates game/_save.sav (57484 bytes), backs up each existing _*.sav
profile as <name>.bak-yyyyMMdd-HHmmss, then replaces it intact. Without profiles it
creates _534446534446.sav (SDFSDF). config_ss.cfg is never created or modified.
A same-second backup-name collision stops the action without replacing any profile.

Six launcher QA rows default off: QA menus, Debug HUD, slow motion (0.05), fast motion
(1.6), AI full power bar, and all game modes unlocked. Before launch, QaParams saves
SplitSecond.params.orig once and merges enabled rows from that pristine baseline.
Off restores original bytes, including the original true mode-unlock line and all
promotional flags. Slow motion takes priority when both speed cheats are enabled.
Quarry DLC is an optional status part checking all nine track/audio files and their
exact source sizes from port.json. The content is baked into the supplied game copy;
there is no DLC toggle. Presence does not verify native track registration or racing.
GLES and the native Vulkan backend are selectable in the launcher. Vulkan uses the
launcher driver probe; both backends use the Split/Second SM3 shader library.
Native rendering and performance still require device verification.

Build `python -X utf8 -B tools/build_apk.py`; a missing real libsplitsecond.so causes a
separate build/stub library to be compiled, never replacing the native worker's output.
The APK receipt records whether it used the stub. Do not start a stub game.
The template adaptive racing icon is retained for this launcher skeleton.
Device acceptance covers the launcher only, not driving or native settings.
