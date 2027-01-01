# Lazy Player

An at-home music player. One computer holds the music; other devices in the house can play it from a browser.

This is an early prototype (milestone 0 of the [plan](docs/PLAN.md)). It opens **one** MP3, FLAC or WAV file, plays it on the computer, and streams it to paired phones and computers. The music library comes next.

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
build/release/lazyplayer "path/to/song.flac"
```

| Option | Effect |
|---|---|
| `--share` | Lets other devices on the home network connect |
| `--headless` | Runs without a window |
| `--port N` | Uses another port (default 7780) |

With `--share`, the window shows an address and a pairing code. Open the address on a phone on the same network and enter the code. Your firewall may ask whether to allow Lazy Player; allow it on private networks only. Traffic is not encrypted, so do not forward the port to the internet.

## Third-party software

Every dependency and its licence is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and on the app's About page. To add one:

1. Add it to `third_party/dependencies.json`.
2. If it ships with the app, add its licence text to `third_party/licenses/`.
3. Run `node tools/dependencies.mjs`. It rejects GPL and other unapproved licences.

## Licence

[Apache License 2.0](LICENSE)
