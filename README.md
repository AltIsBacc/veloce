# Veloce
An in-process, real-time screen recorder for Windows and Android.

## How does it work?
- Windows: frames are read back from GL and piped to ffmpeg (NVENC / AMF / QSV, libx264 fallback).
- Android: the frame is blitted on the GPU into a MediaCodec hardware encoder surface and muxed to mp4. No ffmpeg needed.

## Building
Run:
```
geode build
```
on the project root (needs `GEODE_SDK` set as well).

> See `docs/PLAN.md` for architecture + TODOs.

## License
AAR (All Rights Reserved)
