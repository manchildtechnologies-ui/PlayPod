<p align="center"><img src="docs/banner.png" alt="Play Pod: SMB Music Player for PS5"></p>

# Play Pod

Play Pod is a music player for jailbroken PS5 consoles. It streams music from a shared folder on your PC or NAS, opens on top of whatever is on screen, and can be controlled from your phone.

> **Version 2.0.0.** Tested on one PS5 on firmware **13.60**. Other firmware versions are untested.

## Play through controller

1. Hold **L3 + R3**. From the play button, press **Down** to select **Volume · System**.
2. Press **Cross** to switch to **Volume · Controller**. Use **Left / Right** to adjust the music volume. Start low.
3. Play a track. The controller setting applies to all Play Pod music, including playback started from the phone. Close the card to keep listening. Press **Cross** on the volume row again to restore system output.

The setting lasts until the player session ends. A new session starts on system output. Controller mode mixes stereo to mono for the foreground user's DualSense speaker. It leaves game audio and system settings alone.

If the speaker is unavailable, the player requests a pause. Check the controller connection, remove any headphones, check speaker volume, then press **Play** to retry.

On firmware 13.60 the console reported a mono speaker with an extra external flag (`0x84`). Controller mode accepts this and the plain speaker mask (`0x04`). It rejects routes that report TV, headphone or unknown outputs. Recordings and remote sessions may still include the audio, and the console may reroute already buffered sound. Test at low volume with a non-private clip and check the controller and TV, including when disconnecting the controller.

## Music haptics

Press **L1** on the main player to cycle **Off → Light → Medium → Strong → Off**. The footer shows the selected level. In a list, L1 still goes back one page. Haptics start off each time the overlay launches.

The left and right grips follow the bass in the corresponding stereo channels, with more emphasis on new beats than sustained notes. The effect follows music volume and continues with the card hidden. It works with either audio output. Pausing closes the vibration port.

If the footer shows **Unavailable**, the controller or game may be using the vibration port. Music keeps playing. Change the level or pause and resume to retry. If you see a level but feel nothing, check the PS5 controller vibration setting.

## Music lights

Press **Triangle** on the main player to cycle **Off → Beats → Flow → Off**. Beats pulses the DualSense light bar and changes its color on strong attacks. Flow sweeps through colors, speeding up and brightening with the music. Both work with haptics on or off, even with the card closed.

Turning lights off, pausing or stopping requests the controller's default color. A game can also control the light bar. The player shows **Unavailable** if the console rejects the request and retries while music plays. Leave lights off if you are sensitive to flashing lights.

## Native Control Center Music Card & Lyrics

When Play Pod is playing or paused (local, SMB, USB, or AirPlay), tap the **PS button** to see Play Pod directly inside Sony's native **Control Center Music card** — complete with a custom neon PlayPod background graphic, live cover art thumbnail, track title, artist, live synced lyric line (`♪ ...`), and native Play/Pause/Skip/Volume/Shuffle/Repeat controls. Shuffle state and commands are synchronized with the player.

Click the card to view the **frosted-glass PlayPod Thumbnail + 3-line Live Synced Lyrics panel**. The redundant lyrics toggle has been removed from the card. When Play Pod stops, it yields cleanly back to Sony's Control Center (and coexists cleanly with `ps5-spotify-card` and `ps5-discord-ng`).

## AirPlay audio

Select **AirPlay** on the top row of Play Pod (to the left of **Settings**) and press **Cross** to open the AirPlay panel, then press **Cross** to start the built-in AirPlay audio receiver. Select **PlayPod** from your phone's AirPlay audio output list (on the same network). When prompted for a code, enter the 4-digit PIN shown in the AirPlay panel.

Play Pod displays the track title, artist, album, cover art thumbnail, and timeline progress sent over AirPlay, and automatically looks up time-synced lyrics (press **R1** to view them). Streamed audio plays through whichever output you choose in Play Pod (system TV audio or the DualSense controller speaker) and drives music haptics and lights. Press **Cross** in the AirPlay panel again, or play any library track, to stop AirPlay and stop advertising on the network.

Built-in PS5 Bluetooth A2DP sink (receiving audio from a phone over Bluetooth) is not supported.

## Features

### Music
- **Plays from a network share (SMB):** a Windows PC, Mac or NAS. Nothing is copied to the PS5.
- **Also plays from the PS5 and USB drives**, with Tracks, Artists, Albums and Playlists (`.m3u`) views.
- **MP3, FLAC and WAV** everywhere, and **OGG** from the PS5 or USB.
- **Keeps playing in the background** when the card is closed.
- Shuffle, repeat all, repeat one, and a music volume of its own.

### On the TV
- **Hold L3 + R3** to open the player (with a one-time animated PlayPod intro splash on first launch).
- **Non-debug Now Playing toast:** a sleek top-right glass banner with the Neon PlayPod icon pops up automatically whenever a new track starts while Play Pod is closed.
- **Cover art** from the song file or its folder, and picture thumbnails for folders (tap **R3** to zoom cover art big in the center).
- **5 live audio visualizers:** tap **L3** to cycle Spectrum, Mirror Wave, Fire Bars, Neon Wave, and Aurora.
- **Time-synced lyrics:** press R1 and the cover flips over to show them. They come from an `.lrc` file next to the song, or from [LRCLIB](https://lrclib.net).
- **Artist info:** select **Info** on the top row for a biography and photo from [Wikipedia](https://en.wikipedia.org), when available.
- **Set up from the couch:** enter your network share's details with the controller.
- **Made for large libraries:** jump to any letter, or page through the list with L1 and R1.

### On your phone
- **Scan the QR code** in the player and your phone becomes the remote. There is no app to install.
- Play, pause, skip, seek, volume, shuffle and repeat.
- **Browse and search** your music, then play it on the PS5.
- Cover art, with lyrics a tap away.
- Only phones that have scanned the code can control the player.

## Controls

| Button | In the player | In a list |
| --- | --- | --- |
| **L3 + R3** (hold) | Open or close Play Pod | Open or close Play Pod |
| **Up / Down** | Move between rows | Move through the list |
| **Left / Right** | Move along the buttons, or change a setting | Change letter or page |
| **Cross** | Select (on Volume: switch System / Controller speaker) | Open or play |
| **Circle** | Close | Back one level |
| **Square** | Back to the cover, if lyrics are showing | Back to the player |
| **Triangle** | Cycle controller lights (Off / Beats / Flow) | – |
| **L1** | Cycle music haptics (Off / Light / Medium / Strong) | Previous page |
| **R1** | Show or hide lyrics | Next page |
| **L3** (tap) | Cycle audio visualizer style (Spectrum / Mirror Wave / Fire / Neon / Aurora) | – |
| **R3** (tap) | Zoom cover art big in the center (tap R3 or Circle to close) | – |

## Install

You need a jailbroken PS5 with an **ELF loader on port 9021**.

1. Download **`playpod.elf`** from this repository's Releases page.
2. Put it wherever your payload launcher looks for payloads on the PS5, and launch it there. You can also send it from a PC to port 9021 at your PS5's IP address (like `192.x.x.x`) with any payload sender.
3. When the PS5 says **Play Pod is ready**, hold **L3 + R3**.

Launch `playpod.elf` again whenever the PS5 restarts. If your payload launcher can start payloads automatically, add it there. To update, restart the PS5 and launch the new version.

### Connect to your music

Open Play Pod, press **Up** to the top row, then **Left** twice to **Settings**, and press **Cross**. Fill these in with your controller, then choose **Save and connect**:

| Setting | What to enter |
| --- | --- |
| **PC or NAS address** | Its IP address, like `192.x.x.x` |
| **Shared folder name** | The name it's shared under, like `music` |
| **User name**, **Password** | Your sign-in for the PC or NAS. `Guest` with no password works if the share allows it |

Play Pod tells you whether it connected. The password is stored as plain text on the PS5, so an account made just for music is safest. Play Pod only reads from the share.

You can also edit `/user/data/vintendo-music/music.conf` on the PS5. See [music.conf.example](music.conf.example).

### Music on the PS5 or USB

- On the PS5: `/data/vintendo-music/library`
- On a USB drive: a folder named `music`

If you also use a network share, choose **Refresh library** to find this music.

### Using your phone

Open Play Pod, press **Up** to the top row, then **Left** to **Phone**, and press **Cross**. Scan the code with your phone's camera. The phone must be on the same network as the PS5.

## Privacy and security

- **Lyrics:** when a song has no `.lrc` file, its title, artist, album and length are sent to LRCLIB to look them up.
- **Phone remote:** it uses plain HTTP on port 9133 and answers only devices on your local network that have the key from the QR code. Do not forward this port to the internet.
- **AirPlay:** opt-in only (off by default). Advertises on your local network via mDNS only while active and requires a 4-digit pairing PIN shown on screen.
- **Artist info:** when you open **Info**, the artist's name is sent to Wikipedia to find a biography, and a photo may be downloaded from Wikimedia. While the Info panel stays open, this repeats when the artist changes.
- Like any website, these services can see your IP address. Play Pod does not send your music files, share details or passwords to them.

## Known limits

- Play Pod must be started again after the PS5 restarts.
- Tracks, Artists, Albums and Playlists list only music on the PS5 or USB. Network music is under **SMB folders**.
- OGG files do not play from a network share.

## Building from source

On Linux or WSL, run the tests with `./test.sh`. They need only gcc and Python.

To build for the PS5 you need [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), LLVM 18 tools, and PS5 builds of libsmb2 6.1.0 and OpenSSL 3:

```
PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk LIBSMB2_DIR=/path/to/libsmb2 OPENSSL_DIR=/path/to/openssl PLAYPOD_AIRPLAY=1 ./build.sh
```

With `PLAYPOD_AIRPLAY=1`, the OpenSSL folder's `lib/` must also hold PS5 builds of FFmpeg (`avcodec`, `swresample`, `avutil`), x264, XZ (`lzma`), bzip2, libiconv and zlib. UxPlay and libplist are downloaded at fixed versions.

Omit `PLAYPOD_AIRPLAY=1` to build without the built-in AirPlay receiver (no FFmpeg/UxPlay/libplist required).

| Folder | What it is |
| --- | --- |
| `player/` | The music service: library, decoding, AirPlay, lyrics and phone remote |
| `overlay/` | The card, Now Playing toast, first-open intro, and ShellUI loader |
| `cc/` | Native Control Center Music card Hermes hook and JS bridge |
| `launcher/` | `playpod.elf`, which installs and starts everything |
| `src/` | Code shared by both |
| `third_party/` | Audio decoders and libsmb2 headers |

## Credits and license

Play Pod is free software under the [GNU AGPL v3 or later](LICENSE). Its card is built on the overlay from [dcord](https://github.com/abhi245y/dcord). [NOTICE.md](NOTICE.md) lists everyone whose work it uses.

Play Pod is an unofficial project. It is not affiliated with or endorsed by Sony Interactive Entertainment. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment Inc. Use it at your own risk.
