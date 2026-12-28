# Total Overdose intro cutscene and character-stand research

Status: format discovery only; no cutscene playback is implemented by this document.

## Confirmed facts from this repository's own demo fixture

The demo archive test in `tests/archive_tests.cpp` validates the user's original
`blocks.naz` against independently extracted MAIN control files. Its MAIN type
counts use the enum order in `assets/game_data.hpp`:

```
0 texture
1 font
2 text
3 model
4 fragment
5 movie
6 cutscene
7 sound
8 streamedSoundInfo
9 animation
10 meshColor
```

For `shared.main` (1,206 descriptors), the verified counts are:

- 495 textures
- 187 models
- 77 fragments
- 447 animations
- zero movie and cutscene descriptors

For each localized MAIN (485 descriptors), the verified counts are:

- 4 fonts
- 14 text resources
- 188 sound resources
- 279 streamed-sound-info resources
- zero movie and cutscene descriptors

The fixture also identifies
`/data/Cutsequences/cutsequence_final/attractmode/attractmode.stream`
as a `streamedSoundInfo` descriptor in localized MAIN files. This is evidence
for a cutsequence-related streamed-audio resource, **not** evidence that this
file contains video frames or a complete playable cutscene.

## What public format research establishes

- The community `fmt_kapow` Noesis plugin documents support for `.map`,
  `.main`, `.playerdata`, `.mission`, `.submap`, and `.model`, plus
  animation support. Its published support list does not document a cutscene
  or movie decoder.
- The community TOD Asset Explorer extracts models, textures and character
  animations to GLB and provides a 3D viewer. Its public description does not
  claim cutscene playback.
- The repository's existing `docs/resource-pipeline.md` explicitly states
  that fragment, movie, cutscene and sound decoders are not registered yet.

Therefore the format of the actual intro sequence remains unverified. Do not
interpret the word `Cutsequences` in the path as proof of a video container.
Do not feed `.stream` bytes to a generic video decoder without identifying its
header, packet layout, codec and timing first.

## Implementation plan

### A. Identify the actual intro sequence

1. Enumerate every MAIN descriptor of types fragment, movie, cutscene,
   sound and streamedSoundInfo in all available MAIN files.
2. Record descriptor name, INFO offset, payload index, payload size and
   referenced resource names. Preserve the original case/path.
3. Inspect the `attractmode.stream` payload header and bounded byte samples;
   compare with other known stream resources. Derive fields only from repeated
   samples or an independent parser/reference.
4. Trace fragment/movie/cutscene references to models, animations, cameras,
   audio and timing data. Determine whether the intro is engine-rendered,
   pre-rendered, or a mixture.
5. Add a bounds-checked decoder and host fixtures before enabling playback.

### B. Playback architecture

- Parse and prepare CPU-side resources on a cancellable worker.
- Keep EGL/GLES object creation, upload and destruction on the render thread.
- Represent playback as a timeline of validated events (scene/actor/model,
  animation, camera, audio, subtitles and duration), rather than hard-coding
  a guessed sequence.
- Handle pause/resume, surface recreation, seek/skip and resource cancellation.
- Only transition to the character stand after the real sequence completes or
  the user skips it. Do not substitute the procedural startup diagnostic scene.

### C. Character stand

- Build the stand as a separate viewer state after the intro.
- Reuse the validated model/texture/skeleton readers; load one character at a
  time and release its CPU/GPU resources before replacing it.
- Add a character catalog only after all candidate model names and their
  dependencies are enumerated from the user's archive. Ram and Cruz must not
  be guessed from filename fragments.
- Reuse the existing model orbit/zoom and animation controls where their
  lifecycle is safe. Do not start a full archive/animation scan on the UI or
  render thread.

## Current blockers

1. No verified cutscene/movie/fragment payload decoder or timeline parser.
2. No verified mapping from the attractmode stream-info record to its audio
   stream payload and codec.
3. No proven list of the intro's actor, camera, animation and scene dependencies.
4. Ram preview stability is device-verified on Galaxy A53 in build #156: the
   model loads, animation can be toggled, and the device withstands load without
   crashing. Build #161 changed the selected animation pose, but the latest
   `tod-engine-report` is still needed to diagnose why the pose is static. Do not
   treat this animation-selection issue as the earlier startup crash.

## Acceptance criteria

- The selected intro assets are identified from the user's own archive and
  their binary structures pass malformed-range tests.
- The original intro (not a synthetic substitute) plays with synchronized
  camera, actors, animation and audio on the target Android device.
- Completion/skip transitions to a working character stand.
- Ram, Cruz and each additional supported character can be selected repeatedly
  without crash, stale GPU handles or unbounded memory growth.
- A successful CI build is not counted as device verification.
