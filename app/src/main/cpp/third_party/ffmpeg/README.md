# FFmpeg Android runtime

The Android ARM64 build packages FFmpeg n7.1.1 shared libraries, built from the unmodified upstream source by `scripts/build_ffmpeg_android.sh`.

Enabled components are limited to the Bink demuxer, Bink 1 video decoder, Bink audio decoders, and the supporting format/codec/utility/scaling libraries. FFmpeg is distributed under LGPL 2.1 or later; see the bundled `app/src/main/assets/licenses/FFmpeg-LGPL-2.1.txt`.

Upstream source: https://github.com/FFmpeg/FFmpeg/tree/n7.1.1

The Bink 2 video codec is not implemented by this FFmpeg version. The current native playback stage intentionally supports Bink 1 video only; audio output is a separate integration step.
