# Internal Screen Recorder

Records the game in real time from inside the process.

**Windows:** pipes frames to **ffmpeg** with hardware-accelerated encoding (NVENC / AMF / QSV). Requires `ffmpeg.exe` (set the path in the mod settings or put it on PATH). Toggle with **F9**.

**Android:** encodes with the phone's hardware encoder (MediaCodec), no extra files needed. Use the on-screen **REC** button (bottom-right, not captured in the video).
