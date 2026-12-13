# Unreleased

## Added

- Audio recording: game audio is captured from FMOD and saved as AAC. It can be turned off in the mod settings or the overlay.
- Floating overlay: a draggable button that opens a panel for FPS, bitrate, codec and encoder settings, and for starting and stopping recordings.
- Auto record, configured from the overlay. Attempts can be kept for a new best, a completion or a minimum run percentage.
- Recordings made in a level are saved to a folder for that level.
- Auto record sorts clips into a folder per percentage range and keeps the last 3 in each (configurable). Manual recordings go to a `manual` folder.
- The overlay has an Info tab with recording status and debug details.
- Windows: GPU recording through Media Foundation, with FFmpeg as a fallback.
- Android: finished recordings now appear in the gallery.
- Auto record keeps recording between attempts on Windows instead of stopping and restarting, as Android already did.

# v0.1.0

- Initial project setup.
