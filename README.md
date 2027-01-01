# Lazy Player

An at-home music player. One computer holds the music; other devices in the house can play it from a browser.

This is an early version; see the [plan](docs/PLAN.md). It can:

- scan music folders and sort them by album, artist and genre, even when tags are messy
- play MP3, FLAC and WAV files with no gap between tracks, with a queue, shuffle and repeat
- search the library, and remember the queue for next time
- play on other computers and phones in the house, in their browser, or use them as a remote control

WMA, M4A, OGG and Opus files appear in the library but cannot be played yet.

## Build

You need a C++20 compiler, CMake 3.25+, Ninja, Node.js 24 and [vcpkg](https://github.com/microsoft/vcpkg), with `VCPKG_ROOT` set to the vcpkg folder.

- **Windows:** Visual Studio with the "Desktop development with C++" workload has everything except Node.js. Use its "x64 Native Tools Command Prompt", which also sets `VCPKG_ROOT`.
- **macOS:** Xcode command line tools.
- **Ubuntu 24.04:** `sudo apt install build-essential pkg-config libgtk-4-dev libwebkitgtk-6.0-dev`

```
cmake --preset release
cmake --build --preset release
ctest --preset release -j 4
```

## Run

```
build/release/lazyplayer
```

Choose your music folder when asked. Lazy Player only reads your music files; it never changes them. It looks for new and changed files each time it starts.

You can also open a single file: `lazyplayer "path/to/song.flac"`, or drag it onto the program.

| Option | Effect |
|---|---|
| `--share` | Lets other devices connect, for this run only |
| `--headless` | Runs without a window |
| `--port N` | Uses port N for this computer and N+1 for other devices (default 7780 and 7781) |
| `--data FOLDER` | Keeps the library in another folder |

### Other devices

Sharing is off until you turn it on. Open "Other devices" in the menu, choose "Turn sharing on", and point a phone's camera at the QR code. On a computer, open the address shown and enter the pairing code. Devices stay paired until you remove them on the same page. If a removed device is in the middle of a song, that song may finish.

In the queue, choose where the sound comes out: that device, or the host computer's speakers.

To open another computer's library in the Lazy Player window, use "Look for other computers" on the same page.

- Your firewall may ask whether to allow Lazy Player; allow it on private networks only. On Windows, your home Wi-Fi must also be set to "Private" in the network settings.
- The host computer must be awake.
- Traffic is not encrypted, so do not forward the port to the internet.
- While sharing is on, other computers on the network can see this computer's name.

There is no gap between tracks on the host's speakers. When a browser plays the music, a short gap is possible.

## Scan from the command line

```
build/release/lazyplayer scan --list "path/to/music"
```

This reads MP3, FLAC, WAV, AIFF, M4A, OGG, Opus and WMA files. It never changes them. Later, `lazyplayer scan` with no folder checks the same folders again and opens only new or changed files. Add `--attention` to list files with missing, garbled or duplicate information.

The library (`library.db`), the queue (`session.json`) and the paired devices (`sharing.json`) are in `%LOCALAPPDATA%\Lazy Player` on Windows, `~/Library/Application Support/Lazy Player` on macOS and `~/.local/share/Lazy Player` on Linux. Use `--data FOLDER` to keep them elsewhere. `sharing.json` holds the keys of your paired devices, so do not share it.

## Third-party software

Every dependency and its licence is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and on the app's About page. To add one:

1. Add it to `third_party/dependencies.json`.
2. If it ships with the app, add its licence text to `third_party/licenses/`.
3. Run `node tools/dependencies.mjs --installed build/release`. It rejects GPL and other unapproved licences, and finds indirect C++ libraries that are not listed.

## Licence

[Apache License 2.0](LICENSE)
