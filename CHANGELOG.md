# Changelog

## 2.0.0 (2026-12-31)

- **Controller speaker output:** route Play Pod audio to the DualSense speaker, adjust its volume, and pause if the controller disconnects.
- **Music haptics and lights:** feel music through the controller grips and use Beats or Flow lighting effects.
- **Built-in AirPlay receiver:** pair with a four-digit PIN and stream audio with live track information, artwork, progress, and synced lyrics.
- **Native Control Center Music card:** show track and artwork, control playback, volume, Shuffle, and Repeat. Shuffle state and commands are synchronized with the player; the redundant lyrics toggle has been removed.
- **Lyrics and artist info:** animated synced lyrics, scrollable artist biographies, and artist imagery.
- **Five audio visualizers, cover zoom, first-open intro, and Now Playing notification.**
- **Playback and navigation:** automatic next-track advance, improved shuffled selection, and responsive large-library browsing.
- **Phone remote:** browse and search the library and control playback from a phone on the local network.

The source snapshot includes `SOURCE-MANIFEST.txt` with per-file hashes; its archive checksum is in the adjacent `.sha256` sidecar. See README.md for controls, setup, privacy, and build instructions.

## 1.0.0-beta.3 (2026-12-31)

- **Native PS5 Control Center Music card & Lyrics graphic:** tap the **PS button** while Play Pod is playing (local, SMB, USB, or AirPlay) to control playback from Sony's built-in Control Center Music card, complete with a custom neon PlayPod card background, album thumbnail, live synced lyric subtitle, full-card frosted Thumbnail + 3-line Live Synced Lyrics view when clicked, and a **Show/Hide Lyrics** toggle in the card's `...` menu (and microphone button in the Music drawer). Coexists cleanly with `ps5-spotify-card` and `ps5-discord-ng`.
- **Non-debug Now Playing toast:** a sleek top-right glass banner with the Neon PlayPod icon pops up automatically for 4.5 seconds whenever a new track starts while Play Pod is closed (works in-game without stealing controller input).
- **First-open HD intro splash:** plays the 10-second 640×360 24 fps animated PlayPod intro with stereo sound inside the PlayPod box the first time you open Play Pod (skippable with **Cross** or **Circle**).
- **Neon PlayPod branding everywhere:** custom Neon PlayPod icon used across the overlay header, default cover art / `R3` cover zoom fallback, Now Playing toast, Control Center card, Phone Remote favicon/header, and `playpod-icon.png` in the release bundle.
- **Built-in AirPlay audio receiver:** dedicated top-row **AirPlay** button (left of Settings) with its own panel, 4-digit PIN pairing, ALAC 44.1 kHz → 48 kHz streaming, live track title, artist, album, cover art thumbnail, progress timeline, and automatic time-synced lyrics via LRCLIB (`R1`).
- **Play through controller speaker:** press **Cross** on the Volume row to switch between System (TV) audio and the DualSense controller speaker (48 kHz mono), with strict route checking (`0x04` / `0x84` on 13.60) and automatic pause on controller loss without falling back to the TV.
- **Music haptics:** press **L1** in the player to cycle **Off → Light → Medium → Strong**, driving left/right DualSense grips from stereo bass and drum hits in sync with TV or controller audio.
- **Music lights:** press **Triangle** in the player to cycle **Off → Beats → Flow**, pulsing and shifting the DualSense light bar to the music even with the overlay hidden.
- **Cover art focus (`R3`):** tap **R3** in the player to expand the album cover art big and centered in the middle of the screen; tap **R3** (or **Circle**) again to close.
- **Visualizer styles (`L3`):** tap **L3** in the player to cycle between 5 live audio visualizer styles (**Spectrum**, **Mirror Wave**, **Fire Bars**, **Neon Wave**, **Aurora**).
- **High-visibility button guide:** larger (`18 px`), pure white, evenly spaced bottom shortcut labels across all screens.
- **Auto-advance & true shuffle at track end:** finishing a song now automatically advances to the next track in the queue (even with Repeat Off), and when Shuffle is on, picks a different random track at song end and on Next/Previous.
- **In-place launcher upgrades & smooth Home Screen navigation:** `playpod.elf` now upgrades running services cleanly without requiring a reboot, and fixes periodic 1.5-second Home Screen controller freezes when no game is running.

## 1.0.0-beta.2

- Settings in the player: set up your network share on the PS5, with your controller
- One file, `playpod.elf`, installs and starts everything. A computer and FTP are no longer needed
- An address that doesn't answer no longer makes the player stall

## 1.0.0-beta.1

First public release.

- Music from SMB network shares, the PS5 and USB drives
- Player card on top of any screen, opened with L3 + R3
- Cover art, folder thumbnails, spectrum visualizer and time-synced lyrics
- Phone remote, opened with a QR code
