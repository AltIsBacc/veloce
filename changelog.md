# Unreleased
- Auto record moved from mod settings to the overlay panel. "Auto start" begins recording on level enter. Saving is a separate decision made when an attempt ends: "Save new best", "Save complete", and "Save run %" (OFF disables the run-length criterion). An attempt is kept if any enabled criterion matches.
- Android: auto record pre-roll. On reset the encoder keeps running and only the output file rotates, so each clip starts a configurable number of seconds (default 2) before the previous attempt's reset. Keeps a small ring of encoded packets, not raw frames. Set to OFF to restore one fresh encoder per attempt.
- Floating overlay: draggable bubble that opens a panel to configure (fps, bitrate, codec, encoder) and start/stop recording.
- Floating overlay: press and fade animations on the bubble, modal panel with border and dimmed backdrop.
- Audio recording: game audio is captured from FMOD and muxed into the video (AAC), toggleable in settings and in the overlay.

# v0.1.0
- Initial scaffold.
