# Veloce – plan

## Structure
`src/core` is platform independent: `Recorder` (start/stop, output name, settings), `Pacer` (wall-clock slots),
`RecordButton` (on-screen toggle, drawn after capture), `Backend` (interface). One backend per platform is
selected in CMake (`src/backend/windows|android|unsupported`), each providing `createBackend()`.

## Real-time capture
`Pacer` accepts at most one frame per `1/fps` slot of wall-clock time and stamps it with its real capture time,
so video duration equals recording time at any game fps. Backends receive `submit(ptsUs)` and `stop(endPtsUs)`.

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

## Known gaps / TODO
- [ ] Verify the Android backend on a device (written without one; compiled only against stubs).
- [ ] Verify hook targets + signatures against current bindings (swapBuffers, drawScene, dispatchKeyboardMSG).
- [ ] Hotkey via keybinds-v2 instead of hardcoded F9.
- [ ] Audio: FMOD DSP / `FMODAudioEngine` capture -> second pipe or named pipe -> `-i` audio input / second muxer track.
- [ ] Resolution scaling option (`-vf scale` on Windows; the Android blit can scale for free).
- [ ] Faster Windows path: upload to NVENC via D3D/GL interop instead of CPU readback.
- [ ] Deterministic/offline render mode (fixed dt) for lag-free output.
- [ ] Redirect ffmpeg stderr to a log file; surface errors in-game.
- [ ] Windows: last captured frame is lost to the PBO latency at stop (previous frame is held instead).
- [ ] Android: make the recording visible in the gallery (media scan).
- [x] Auto record pre-roll on Android: encoded packet ring in MediaCodecBackend, muxer rotates on reset.
- [ ] Auto record pre-roll on Windows: needs raw H.264 out of ffmpeg plus a remux step.
- [ ] Verify Android pre-roll on device: clip start alignment, A/V sync after rotate, memory at 30 Mb/s with 10 s.
- [ ] Replace logo.png.
- [ ] Don't bundle ffmpeg unless licensing is checked (GPL/LGPL build matters).
