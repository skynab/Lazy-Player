# Lazy Player

<img src="web/src/icon.svg" alt="" width="96">

An at-home music player. One computer holds the music; other devices in the house can play it from a browser.

The [guide](docs/GUIDE.md) explains how to install and use it. The [plan](docs/PLAN.md) shows what is done. It can:

- scan music folders and sort them by album, artist and genre, even when tags are messy
- play MP3, FLAC, WAV, AIFF, M4A (AAC and Apple Lossless), Ogg, Opus and WMA files, with a queue, shuffle and repeat
- play tracks with no gap between them
- keep playlists and favourites, and read and write M3U playlist files
- play quiet and loud albums at a similar volume
- look for missing album covers online, only when asked
- show lyrics from tags or `.lrc` files, and what was played recently and most
- notice new music by itself
- tidy the files when asked: duplicates, folders, file names, spellings, missing tags and covers, with a preview and undo
- browse by album, artist, genre, year or folder, search everything, and remember the queue for next time
- speak English or Japanese, with room for other languages
- follow the keyboard's media keys, and show the song in the system's own media controls
- play on other computers and phones in the house, in their browser, or use them as a remote control

Copy-protected WMA and M4P files appear in the library but cannot be played.

## Build

You need a C++20 compiler, CMake 3.25+, Ninja, Node.js 24 and [vcpkg](https://github.com/microsoft/vcpkg), with `VCPKG_ROOT` set to the vcpkg folder.

- **Windows:** Visual Studio with the "Desktop development with C++" workload has everything except Node.js. Use its "x64 Native Tools Command Prompt", which also sets `VCPKG_ROOT`.
- **macOS:** Xcode command line tools and `brew install pkgconf` (also `nasm` on Intel Macs).
- **Ubuntu 24.04:** `sudo apt install build-essential nasm pkg-config libgtk-4-dev libwebkitgtk-6.0-dev`

```
cmake --preset release
cmake --build --preset release
ctest --preset release -j 4
```

## Add a language

1. Run `node tools/languages.mjs fr "Français"`, with the language's code and its own name. This makes `web/src/languages/fr.json`, with the English text as the key.
2. Fill in the empty text. Keep names in braces such as `{title}`, and `**` around bold text. For text with a number, such as `{n} songs`, a language may give a form for each plural: `{"one": "…", "other": "…"}`.
3. To translate the help page too, copy `docs/GUIDE.md` to `docs/GUIDE.fr.md` and translate it. Otherwise it stays English.
4. Build. The language is then in the list at the end of the menu.

`node tools/languages.mjs --check` finds missing text. GitHub Actions runs it, so new English text needs a translation in every language; run step 1 again to add the new text to a file.

## Make the packages

| System | Command | Result, in `build/release/packages` |
|---|---|---|
| Windows | `cmake --build --preset release --target installer` | Setup program; needs [NSIS](https://nsis.sourceforge.io/) 3 |
| Windows | `cmake --build --preset release --target package` | Portable zip |
| macOS | `cmake --build --preset release --target package` | Disk image |
| Ubuntu 24.04 | `cmake --build --preset release --target package` | `.deb` package |

GitHub Actions makes all of these for every push to `main` or `dev`, and installs and starts each one.

To release a version, set it in `CMakeLists.txt`, `vcpkg.json` and `web/package.json`, then push a tag such as `v1.0.0`. GitHub Actions prepares a draft release with the packages and FFmpeg's source code. Check it, then publish it on GitHub. The packages are not signed, so Windows and macOS warn about them.

## Run

```
build/release/lazyplayer
```

On macOS the program is `build/release/Lazy Player.app/Contents/MacOS/Lazy Player`. On Windows, `Lazy Player.exe` is the same program without a console window.

Choose your music folder when asked. Lazy Player only reads your music files, unless you ask it to tidy them under "File health". It notices new and changed files by itself. Network drives do not always report changes; use "Scan again" under "Music folders" for those.

You can also open a single file: `lazyplayer "path/to/song.flac"`, or drag it onto the program.

| Option | Effect |
|---|---|
| `--share` | Lets other devices connect, for this run only |
| `--headless` | Runs without a window |
| `--tray` | Starts in the tray, without opening the window (Windows) |
| `--port N` | Uses port N for this computer and N+1 for other devices (default 7780 and 7781) |
| `--data FOLDER` | Keeps the library in another folder |

### On Windows

The app can start by itself when you sign in; this is off unless you turn it on under "Other devices". A tray icon has play, pause, next and quit. While sharing is on, closing the window leaves Lazy Player running in the tray so that other devices can keep playing. These are not available on macOS and Linux yet.

### Playlists

Use the "More" button beside a song, or "Add to playlist" on an album. To bring in playlists from another program, use "Import a playlist file" on the Playlists page. Songs are found by file name and folder, so a playlist from an old computer works too.

### Other devices

Sharing is off until you turn it on. Open "Other devices" in the menu, choose "Turn sharing on", and point a phone's camera at the QR code. On a computer, open the address shown and enter the pairing code. Devices stay paired until you remove them on the same page. There you can also set a password that replaces the code. If a removed device is in the middle of a song, that song may finish.

In the queue, choose where the sound comes out: that device, or the host computer's speakers.

To open another computer's library in the Lazy Player window, use "Look for other computers" on the same page.

- Your firewall may ask whether to allow Lazy Player; allow it on private networks only. On Windows, your home Wi-Fi must also be set to "Private" in the network settings.
- The host computer must be awake. On Windows and macOS, Lazy Player stops it from going to sleep by itself while another device plays.
- Traffic is not encrypted, so do not forward the port to the internet.
- While sharing is on, other computers on the network can see this computer's name.

If a browser cannot play a format such as WMA, the host makes a temporary FLAC copy. These copies are in the `converted` folder beside the library, take up at most 2 GB, and can be deleted at any time.

There is no gap between tracks on the host's speakers. When a browser plays the music, a short gap is possible.

## Scan from the command line

```
build/release/lazyplayer scan --list "path/to/music"
```

This reads MP3, FLAC, WAV, AIFF, M4A, OGG, Opus and WMA files. It never changes them. Later, `lazyplayer scan` with no folder checks the same folders again and opens only new or changed files. Add `--attention` to list files with missing, garbled or duplicate information.

The library (`library.db`), the queue (`session.json`) and the paired devices (`sharing.json`) are in `%LOCALAPPDATA%\Lazy Player` on Windows, `~/Library/Application Support/Lazy Player` on macOS and `~/.local/share/Lazy Player` on Linux. Use `--data FOLDER` to keep them elsewhere. `sharing.json` holds the keys of your paired devices, and a hash of the password if you set one, so do not share it.

## Third-party software

Every dependency and its licence is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and on the app's About page. To add one:

1. Add it to `third_party/dependencies.json`.
2. If it ships with the app, add its licence text to `third_party/licenses/`.
3. If it is LGPL, it must be built as a separate library file ("linking": "shared").
4. Run `node tools/dependencies.mjs --installed build/release`. It rejects GPL and other unapproved licences, and finds indirect C++ libraries that are not listed.

FFmpeg is built from `vcpkg/ports/ffmpeg` with only the audio parts Lazy Player needs, and without its GPL parts. It is a set of separate library files (`avcodec`, `avformat`, `avutil` and `swresample`) beside the program, which you may replace with your own build.

## Licence

[Apache License 2.0](LICENSE)
