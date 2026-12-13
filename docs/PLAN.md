# Architecture and roadmap

## Project layout

| Path                      | Contents                                                |
| ------------------------- | ------------------------------------------------------- |
| `src/main.cpp`            | Game hooks, auto record logic and mod startup           |
| `src/core`                | Platform-independent code                               |
| `src/backend/windows`     | Media Foundation and FFmpeg recording backends          |
| `src/backend/android`     | MediaCodec recording backend                            |
| `src/backend/unsupported` | Placeholder for other platforms                         |

The main components in `src/core` are:

| Component      | Responsibility                                               |
| -------------- | ------------------------------------------------------------ |
| `Recorder`     | Starts and stops recordings and names output files           |
| `Clips`        | Names clip folders and trims old auto record clips           |
| `Pacer`        | Limits capture to the target frame rate                      |
| `Backend`      | Interface implemented by each platform's encoder             |
| `AudioCapture` | Taps FMOD output into a ring buffer                          |
| `Overlay`      | Floating button and settings panel                           |
| `Config`       | Reads mod settings and auto record options                   |
| `Store`        | Persists auto record options and overlay positions           |
| `MediaScan`    | Registers finished files with the Android media scanner      |

CMake selects one backend folder per platform, and each one provides `createBackend()`.

## Frame timing

`Pacer` accepts at most one frame in each `1/fps` interval of wall-clock time and stamps it with its actual capture time. The length of the video therefore matches the length of the recording, even when the game runs faster or slower than the target frame rate.

The overlay is drawn after the frame has been captured, so it never appears in the output.

## Audio

`AudioCapture` adds a DSP to FMOD's master channel group and copies the output into a ring buffer. Each backend encodes this as AAC and muxes it with the video.

## Auto record

Each attempt is recorded to a temporary file and judged when it ends. The start percentage is taken on the first update after a reset, and the end percentage is the highest value reached. Tracking the range this way avoids relying on death hooks.

Kept clips are renamed to:

```
<output folder>/<level name> (<level id>)/<start>-<end>/<timestamp>.mp4
```

Percentages are zero-padded to three digits. If **Keep last** is not zero, the oldest timestamp-named clips in that folder are then deleted until it holds no more than that many. Manual recordings go to a `manual` folder and are never trimmed.

All other clips are deleted. Recording keeps running from one attempt to the next on every backend: the output switches to a new file and the previous file is finalized in the background.

- Android reuses the encoder and switches files at the next keyframe.
- Windows cannot retarget a sink writer or an `ffmpeg` process to a new file, so the next file's writer or process is started in the background. Frames go to the new file once it is ready, and the previous one is finalized on a worker thread.

If a switch cannot start, for example because earlier files are still being finalized, the recording is stopped and started again.

## Windows

Frames are captured just before `CCEGLView::swapBuffers` presents them. Veloce first tries the Media Foundation backend and falls back to FFmpeg if it cannot start.

### Media Foundation (default)

The frame stays on the GPU throughout:

1. The back buffer is copied into a Direct3D 11 texture shared with OpenGL (`WGL_NV_DX_interop2`).
2. The Direct3D video processor converts it into an NV12 texture that is created for that frame only, so a texture the encoder may still be reading is never written again.
3. Once a D3D11 event query reports that the conversion has finished, the frame is passed to a Media Foundation sink writer, which encodes it with a hardware encoder and writes the MP4.

Frames are dropped while the window size differs from the size at the start of the recording, or while the encoder's queue is full.

### FFmpeg (fallback)

1. Frames are read back asynchronously through pixel buffer objects.
2. A writer thread pipes raw video to `ffmpeg`, and audio is sent over a named pipe.
3. FFmpeg encodes with NVENC, AMF or QSV, or in software with libx264 or libx265.

The writer repeats the previous frame to fill any gaps, so dropped or late frames do not change the video's length. FFmpeg is not bundled with the mod. Its licensing (GPL or LGPL, depending on the build) would need to be reviewed before it could be.

## Android

Frames are captured after `CCDirector::drawScene`:

1. The default framebuffer is copied into a texture.
2. A render thread with a shared EGL context draws the texture onto the `MediaCodec` input surface.
3. `AMediaMuxer` writes the encoded output to an MP4 with a variable frame rate.

No pixels are read back to the CPU. If the encoder rejects the High profile, the default profile is used, and if it rejects the native resolution, the long side is reduced to 1920 and then 1280 pixels. Recording stops if the game's EGL context changes, for example when the app is sent to the background.

The input surface functions require API level 26 and are loaded at runtime, because Geode supports older versions of Android.

## Roadmap

- Verify the Windows `swapBuffers` hook against the current bindings.
- Add a resolution scaling option.
- Add an offline rendering mode with a fixed time step for lag-free output.
- Write FFmpeg's error output to a log file and show failures in game.
- Keep the final frame in the FFmpeg backend, which is currently lost to readback latency.
- Add auto record pre-roll, keeping a few seconds of footage from before each attempt. This needs a buffer of encoded packets, since a raw frame buffer would be too large.
- Replace the placeholder logo.
