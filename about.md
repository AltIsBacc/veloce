# Veloce

Records the game in real time from inside the process.

**Windows:** pipes frames to **ffmpeg** with hardware-accelerated encoding (NVENC / AMF / QSV). Requires `ffmpeg.exe` (set the path in the mod settings or put it on PATH). Toggle with **F9**.

**Android:** encodes with the phone's hardware encoder (MediaCodec), no extra files needed. Tap the floating **REC** bubble (drag it anywhere) to open the panel, adjust FPS / bitrate / codec and press **START**. The overlay is not captured in the video.
