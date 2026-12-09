# Internal Screen Recorder
Geode mod: in-process, real-time screen recorder for Windows and Android.

- Windows: frames are read back from GL and piped to ffmpeg (NVENC / AMF / QSV, libx264 fallback).
- Android: the frame is blitted on the GPU into a MediaCodec hardware encoder surface and muxed to mp4. No ffmpeg needed.

Build: `geode build` (needs `GEODE_SDK` set). See `docs/PLAN.md` for architecture + TODOs.

## Layout
- `src/core` - shared: recorder state machine, wall-clock pacer, settings, on-screen button, `Backend` interface
- `src/backend/windows` - ffmpeg backend
- `src/backend/android` - NDK MediaCodec backend
- `src/backend/unsupported` - stub for other platforms
