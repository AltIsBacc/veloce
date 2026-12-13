# Veloce

A real-time, in-process screen recorder for Geometry Dash, built as a [Geode](https://geode-sdk.org) mod for Windows and Android.

## Features

- Hardware-accelerated H.264 or HEVC recording to MP4.
- Game audio captured directly from FMOD and saved as AAC.
- Video length matches recording time, whatever frame rate the game is running at.
- Auto record, which keeps only the attempts worth keeping: new bests, completions or long runs.
- A draggable on-screen button and settings panel that never appear in the video.
- A configurable hotkey (F9 by default).

## Requirements

- Geometry Dash 2.2091
- Geode 6.1.0
- **Windows:** a GPU with a hardware video encoder. [FFmpeg](https://ffmpeg.org) is only needed as a fallback when the built-in GPU path is unavailable.
- **Android:** no additional software.

## Usage

On Android, tap the floating **REC** button to open the panel, adjust the options and press **START**.

On Windows, press **F9** to start and stop recording. To use the on-screen button and configure auto record, enable **Floating overlay** in the mod settings.

Recordings are saved to the `recordings` folder inside the mod's save directory unless you choose another **Output folder**. Recordings are sorted like this:

```
<level name> (<level id>)/
    026-051/            auto record, one folder per start and end percentage
        <timestamp>.mp4
    manual/             recordings you stop while in the level
        <timestamp>.mp4
manual/                 recordings you stop outside a level
    <timestamp>.mp4
```

### Auto record

With **Auto start** enabled, every attempt is recorded and then kept or discarded when it ends. An attempt is kept if it matches any enabled rule:

| Option          | Keeps the attempt when                                                 |
| --------------- | ---------------------------------------------------------------------- |
| Save new best   | It beats your normal mode best (not in practice mode or from a start position) |
| Save complete   | The level is completed                                                 |
| Save run %      | The run covers at least the chosen percentage of the level             |

**Keep last** limits how many clips each percentage folder holds (3 by default, **ALL** for no limit). When a folder is over the limit, the oldest clips are permanently deleted, including completions. Renamed files are not counted or deleted, and manual recordings are never deleted.

The overlay's **Info** tab shows the recording status, encoder, capture and game frame rates, dropped frames, free space and output folder. Include it when you report a problem.

## Settings

| Setting           | Default                    | Description                                              |
| ----------------- | -------------------------- | -------------------------------------------------------- |
| FPS               | 60                         | Frame rate, from 15 to 240                               |
| Bitrate (Mbps)    | 30 (Windows), 16 (Android) | Target video bitrate, from 1 to 200                      |
| Codec             | h264                       | `h264` or `hevc`                                         |
| Record audio      | On                         | Include the game's audio in the video                    |
| Floating overlay  | Android only               | Show the on-screen button                                |
| Toggle hotkey     | F9                         | Start or stop recording                                  |
| Output folder     | Mod save directory         | Where recordings are saved                               |
| Encoder           | auto                       | Windows FFmpeg fallback only: `auto`, `nvenc`, `amf`, `qsv` or `software` |
| ffmpeg path       | From `PATH`                | Windows only: location of `ffmpeg.exe`                   |

## Building

Install the [Geode CLI and SDK](https://docs.geode-sdk.org/getting-started/), make sure `GEODE_SDK` is set, then run this from the project root:

```sh
geode build
```

GitHub Actions also builds the Windows and Android binaries on every push.

## Documentation

- [Architecture and roadmap](docs/PLAN.md)
- [Changelog](changelog.md)

## License

All rights reserved.
