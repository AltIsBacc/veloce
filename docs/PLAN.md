# Veloce – plan

## Structure
`src/core` is platform independent:
- `Recorder`: start/stop, output naming, settings.
- `Pacer`: wall-clock frame slots.
- `Backend`: encoder interface.
- `AudioCapture`: FMOD DSP tap feeding a ring buffer.
- `Overlay`: floating bubble and settings panel, drawn after capture.
- `MediaScan`: registers finished files with the Android media scanner.

One backend per platform is selected in CMake (`src/backend/windows|android|unsupported`), each providing `createBackend()`.

## Real-time capture
`Pacer` accepts at most one frame per `1/fps` slot of wall-clock time and stamps it with its real capture time,
so video duration equals recording time at any game fps. Backends receive `submit(ptsUs)` and `stop(endPtsUs)`.

## Audio
`AudioCapture` taps the game's FMOD output into a ring buffer. Windows streams it to ffmpeg over a named pipe (`-c:a aac`).
Android feeds it to an AAC `AMediaCodec` and muxes it as a second track.

## Auto record
Per attempt, `PlayLayer` hooks start a silent recording to `pending.mp4` on every reset and decide when the attempt ends.
The first `postUpdate` after a reset fixes the start percent and every frame raises the end percent, so the run range does not
depend on death hooks. An attempt is kept if any enabled criterion matches:
- complete
- new best (normal mode only, no practice, no startpos)
- run length of at least the configured percent

Kept clips are renamed to `<output>/<level> (<id>)/<timestamp>_<start>-<end>.mp4` and scanned on Android. Others are deleted.

## Windows backend
Hook `CCEGLView::swapBuffers` -> PBO async `glReadPixels` (pts follows the frame through the 1-frame PBO latency)
-> bounded queue (drops on overflow) -> writer thread -> ffmpeg stdin (rawvideo rgba, constant fps)
-> `vflip,format=yuv420p` -> hw encoder -> mp4. The writer fills slot gaps by holding the previous frame and
pads to the stop time, so dropped or late frames never change the video duration.

## Android backend
Hook `CCDirector::drawScene` (post) -> `glCopyTexSubImage2D` of the default framebuffer into a texture ->
shared EGL context draws it onto the `AMediaCodec_createInputSurface` window with `eglPresentationTimeANDROID(pts)`
-> encoder drain thread -> `AMediaMuxer` mp4 (variable frame rate, real timestamps). No CPU readback or colour conversion.
`AMediaCodec_createInputSurface` / `signalEndOfInputStream` are API 26 and resolved with `dlsym` (Geode minimum is 23).
Falls back from High profile to default, and from native size to 1920 / 1280 long side if the encoder rejects the config.
Recording stops automatically if the EGL context changes (app backgrounded).

## Done
- [x] Android backend verified on a device.
- [x] Hotkey through a keybind setting.
- [x] Audio capture and muxing on both platforms.
- [x] Android: recordings visible in the gallery (media scan).
- [x] Auto record with per-level save folders and configurable save criteria.

## TODO
- [ ] Verify the Windows hook targets against current bindings (`swapBuffers`).
- [ ] Resolution scaling option (`-vf scale` on Windows; the Android blit can scale for free).
- [ ] Faster Windows path: upload to NVENC via D3D/GL interop instead of CPU readback.
- [ ] Deterministic/offline render mode (fixed dt) for lag-free output.
- [ ] Redirect ffmpeg stderr to a log file; surface errors in-game.
- [ ] Windows: last captured frame is lost to the PBO latency at stop (previous frame is held instead).
- [ ] Auto record pre-roll: keep 3 s of footage before the attempt reset. Needs an encoded packet ring (Android MediaCodec output; Windows needs raw H.264 + remux). A raw frame ring is ~1.5 GB at 1080p60.
- [ ] Replace logo.png.
- [ ] Don't bundle ffmpeg unless licensing is checked (GPL/LGPL build matters).
