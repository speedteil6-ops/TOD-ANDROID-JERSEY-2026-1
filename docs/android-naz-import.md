# Android NAZ import

The Activity exposes a Storage Access Framework picker for a user-selected archive.
The selected file is streamed in 1 MiB chunks to `files/game-data/blocks.naz` on a
single background executor. The temporary `.part` file is removed after failures.
JNI opens the game-data directory through the existing VFS and NAZ decoder, counts
archive entries, finds `.main` entries case-insensitively, decodes each MAIN, and
reports found/parsed/failed counts plus the sum of MAIN header descriptor counts.

The graphics smoke test and RenderThread remain unchanged. The archive is not bundled
inside the APK. No broad storage permission is required because the user explicitly
selects the file through `ACTION_OPEN_DOCUMENT`.

## Verification status

- Host CMake build of the archive core with UBSan: passed.
- CTest against the supplied original PC demo `blocks.naz` and six MAIN controls: 7/7 passed.
- Java Activity import and JNI validation path: source-reviewed; not device-tested.
- Android Gradle APK build: not performed in this environment.
- Device verification of this new import UI/JNI path: not performed. The previously
  installed smoke-test APK is unchanged.
