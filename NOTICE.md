# Third-party notices

Play Pod is licensed under the GNU Affero General Public License, version 3 or later (see [LICENSE](LICENSE)). It includes or links the work below.

| Work | Used for | License |
| --- | --- | --- |
| [dcord](https://github.com/abhi245y/dcord) | The in-game overlay that the card and its audio relay are built on (`overlay/`, `src/`), modified | AGPL-3.0-or-later |
| [ps5-dualsense-overlay](https://github.com/erickdavestech/ps5-dualsense-overlay) and [shsrv](https://github.com/ps5-payload-dev/shsrv) by John Törnblom | The loader in `overlay/vendor/shellui-loader/`, modified. See its `SOURCES.md` | GPL-3.0-or-later |
| Kabuki weather card | The HTTPS client used to fetch lyrics (`player/musicd.cpp`), modified | GPL-3.0-or-later |
| [dr_libs](https://github.com/mackron/dr_libs) (dr_mp3, dr_flac, dr_wav) by David Reid | Audio decoding | Public domain or MIT-0 |
| [stb_vorbis](https://github.com/nothings/stb) and [stb_image](https://github.com/nothings/stb) by Sean Barrett | Audio decoding and first-open intro JPEG decoding | Public domain or MIT |
| [ps5-spotify-card](https://github.com/Maksio2019/ps5-spotify-card) and [ps5-discord-ng](https://github.com/geodox/ps5-discord-ng) | Hermes `evaluateJavaScript` cave, remote ptrace/mmap, and cooperative `shellui_coord.h` (`cc/`), modified | MIT |
| [libsmb2](https://github.com/sahlberg/libsmb2) 6.1.0 by Ronnie Sahlberg | Network shares, statically linked | LGPL-2.1-or-later |
| [OpenSSL](https://www.openssl.org) 3.5.2 | HTTPS and AirPlay crypto, statically linked | Apache-2.0 |
| [UxPlay](https://github.com/FDH2/UxPlay) (protocol library, `mdnsd`, `llhttp`, `playfair`, `fairplay_v2`) | Built-in AirPlay audio receiver (when built with `PLAYPOD_AIRPLAY=1`) | GPL-3.0-or-later / LGPL-2.1-or-later / MIT |
| [libplist](https://github.com/libimobiledevice/libplist) | AirPlay property list parsing (when built with `PLAYPOD_AIRPLAY=1`) | LGPL-2.1-or-later |
| [FFmpeg](https://ffmpeg.org) (`libavcodec`, `libswresample`, `libavutil`) | AirPlay ALAC decoding and 44.1 kHz → 48 kHz resampling (when built with `PLAYPOD_AIRPLAY=1`) | LGPL-2.1-or-later / GPL-2.0-or-later |
| [x264](https://www.videolan.org/developers/x264.html) | Linked in through FFmpeg (when built with `PLAYPOD_AIRPLAY=1`); Play Pod does not encode video | GPL-2.0-or-later |
| [libiconv](https://www.gnu.org/software/libiconv/) 1.17, [XZ Utils](https://tukaani.org/xz/) (`liblzma`) 5.4.6, [zlib](https://zlib.net) and [bzip2](https://sourceware.org/bzip2/) | FFmpeg dependencies (when built with `PLAYPOD_AIRPLAY=1`) | LGPL-2.1-or-later, public domain, zlib and bzip2 licenses |
| [Mirage](https://github.com/holdmysocks/ps5-mirage) (`ps5_netdb.c`) | Numeric IPv4/IPv6 `getaddrinfo` shim for PS5 (`player/airplay/ps5_netdb.c`), modified | GPL-3.0-or-later |
| [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) by John Törnblom | Build tools and runtime | See the project |

libsmb2 can be replaced: `build.sh` relinks Play Pod with whichever build `LIBSMB2_DIR` points to.

Lyrics are provided by [LRCLIB](https://lrclib.net).

## Band Info

Artist biographies are excerpts from English Wikipedia contributors, reformatted for PlayPod under [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). Find the artist article and its revision history at https://en.wikipedia.org. Select its image for individual Wikimedia file credits and license terms.
