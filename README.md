# Lazy Player

An at-home music player. One computer holds the music; other devices in the house can play it from a browser.

This is an early version; see the [plan](docs/PLAN.md). It can:

- scan music folders and sort them by album, artist and genre, even when tags are messy
- play MP3, FLAC and WAV files with no gap between tracks, with a queue, shuffle and repeat
- search the library, and remember the queue for next time
- play on another computer or phone in the house, in its browser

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
| `--share` | Lets other devices on the home network connect |
| `--headless` | Runs without a window |
| `--port N` | Uses another port (default 7780) |
| `--data FOLDER` | Keeps the library in another folder |

With `--share`, "Other devices" in the menu shows an address and a pairing code. Open the address on a phone on the same network and enter the code. Your firewall may ask whether to allow Lazy Player; allow it on private networks only. Traffic is not encrypted, so do not forward the port to the internet.

There is no gap between tracks on the host's speakers. When a browser plays the music, a short gap is possible.

## Scan from the command line

```
build/release/lazyplayer scan --list "path/to/music"
```

This reads MP3, FLAC, WAV, AIFF, M4A, OGG, Opus and WMA files. It never changes them. Later, `lazyplayer scan` with no folder checks the same folders again and opens only new or changed files. Add `--attention` to list files with missing, garbled or duplicate information.

The library (`library.db`) and the queue (`session.json`) are in `%LOCALAPPDATA%\Lazy Player` on Windows, `~/Library/Application Support/Lazy Player` on macOS and `~/.local/share/Lazy Player` on Linux. Use `--data FOLDER` to keep it elsewhere.

## Third-party software

Every dependency and its licence is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and on the app's About page. To add one:

1. Add it to `third_party/dependencies.json`.
2. If it ships with the app, add its licence text to `third_party/licenses/`.
3. Run `node tools/dependencies.mjs --installed build/release`. It rejects GPL and other unapproved licences, and finds indirect C++ libraries that are not listed.

## Licence

[Apache License 2.0](LICENSE)
