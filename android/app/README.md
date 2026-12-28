# Split/Second Android integration

The shared launcher snapshot is in `android/launcher`. Keep changes local to this copy.

GamePages and OptionActions populate the in-game port pages from port.json.
Offline cheats have their own page: full power, rival power, race speed and content unlock.
All default off (speed 100), apply without restarting, and are suppressed during LAN.
Reopen selection screens after changing content unlock; saves retain real progress.
The host overrides registered QA reads; it never edits SplitSecond.params.
Language selection overrides the ssversion.ini LANG query, preserving the file.

Game and Quarry must use the same selected folder. The game folder is read-only:
installation writes use userdata/overlay, progress uses userdata/Documents, and
texture conversion uses userdata/texture-caches/<installation identity>.

SessionService stays started in foreground during the native game, receives
onTaskRemoved, records a clean exit and ends the process within a bounded grace
period. Completed save transactions are synced before publication; an interrupted
replacement leaves the previous save intact. An in-progress race is not serialized
as a resumable checkpoint. Device lifecycle and filesystem checks remain required.

Run python -X utf8 android/app/test_game_language.py and
python -X utf8 tools/test_port_settings.py. Build with
python -X utf8 -B tools/build_apk.py. A library must be rebuilt for native changes;
a Java-only package can otherwise contain an older native library.
