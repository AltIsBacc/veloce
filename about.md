# Veloce

Record Geometry Dash in real time, straight from inside the game.

- Hardware-accelerated H.264 or HEVC video
- Game audio included
- Auto record that keeps your new bests, completions and long runs
- An on-screen button that never shows up in your videos

## Getting started

**Android:** tap the floating **REC** button (drag it anywhere you like), adjust the options and press **START**. No extra files are needed.

**Windows:** press **F9** to start and stop recording. Enable **Floating overlay** in the mod settings to get the on-screen button and the auto record options.

On Windows, Veloce records directly on the GPU where it can. If your PC does not support that, it uses **FFmpeg** instead: put `ffmpeg.exe` on your PATH or select it in the mod settings.

## Auto record

Turn on **Auto start** in the panel to record every attempt. When an attempt ends, it is kept if it matches any option you have enabled:

- **Save new best:** you beat your normal mode best
- **Save complete:** you finished the level
- **Save run %:** your run covered at least that much of the level

Saved clips are sorted into a folder per level, then a folder per start and end percentage. **Keep last** limits how many clips each of those holds (3 by default). The oldest are permanently deleted, including completions; rename a clip to keep it.

Manual recordings go into a `manual` folder and are never deleted.

The **Info** tab shows recording status and debug details such as the encoder and dropped frames.
