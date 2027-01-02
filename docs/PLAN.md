# Lazy Player: build plan

Lazy Player scans a folder of music files, organises them by artist, album and genre, and plays them. One computer holds the music. Any other computer or phone in the house can browse the library and play it.

Status: approved, using the web-based interface. See the [README](../README.md) to build it.

- Milestone 0 is built and works on Windows, and passes its tests on macOS and Linux. Still to check: a real phone, and sound and the window on macOS and Linux.
- Milestone 1 is built. Still to check: a real music collection.
- Milestone 2 is built and works on Windows. Still to check: everyday use. The "choose a folder" dialog exists only on Windows; other systems use a text box.
- Milestone 3 is built and tested on one Windows PC. Still to check: a real phone, a second computer, and finding other computers over a real network.
- Milestone 4 is built and works on Windows. Media keys are also written for macOS and Linux, but still have to be tried on a real Mac and a Linux desktop. The tray icon and keeping Linux awake are not done for other systems.
- Everything in the version 1 list below is now built.
- Milestone 5: packages for all three systems are built, installed and started by GitHub Actions; the Windows one was also tried by hand. Still to do before version 1.0: try each package on a clean computer, and decide whether to pay for signing.
- On Windows the app can start at sign-in, hidden in the tray. Off unless asked for.
- The interface can be translated, with one file for each language. Japanese is the first. The installer, the command line and messages before the window opens are still English.
- Milestone 6 has begun: even volume, lyrics, listening history, looking up missing covers and tidying the files are built.

## 1. Main design decision

**A C++ application with a built-in web server, and one web-based interface used by every device.**

```
 Host computer                                       Other devices
+-----------------------------------------------+
| lazyplayer (C++)                              |
|                                               |    +-------------------------+
|  Scanner --> Library DB --> HTTP API + events |<-->| Phone / tablet browser  |
|  (TagLib)    (SQLite)       (cpp-httplib)     |    | plays on the phone      |
|                                  ^            |    +-------------------------+
|  Audio engine --> speakers       |            |    +-------------------------+
|  (miniaudio)                     |            |<-->| Another PC              |
|                                  v            |    | browser or Lazy Player  |
|  Desktop window (webview) showing the web UI  |    +-------------------------+
+-----------------------------------------------+
```

The server, scanner, database and audio engine are C++. The interface is HTML and TypeScript, shown in a native desktop window on the host and in the browser everywhere else.

Reasons:

- Phones work from the first streaming release, including iPhones, with no app store or separate mobile app.
- There is one interface to build and maintain.
- It avoids a large GUI toolkit with licence conditions.

The cost is that the interface is not C++. The all-C++ alternatives:

| Option | Licence | Why not the first choice |
|---|---|---|
| Qt 6 / QML | LGPL v3 or commercial; some modules GPL v3 only | Best all-C++ choice. Needs LGPL compliance, care over modules, and a real app on every phone before a phone can play anything. |
| Dear ImGui | MIT | Made for tools and debug panels. Hard to make comfortable for a music library, and weak on phones. |
| Slint | GPL v3, royalty-free or commercial | Licence terms are more complicated than this project needs. |

If an all-C++ interface matters more than easy phone access, choose Qt. Sections 3 to 6 stay mostly the same.

## 2. What it will do

OFPlayer is a useful guide for the interface: sidebar, album grid, queue, playback bar and full-screen "now playing" page. Its free edition runs only on Windows and leaves out LAN streaming, which is a main goal here.

**Version 1**

- Add one or more music folders; rescan for added, changed and removed files
- Browse by artist, album, genre, year and folder; search everything
- Album art from tags or from images such as `folder.jpg`
- Play, pause, seek, next, previous, volume, shuffle, repeat, editable queue
- Gapless playback on the host, which matters for live and classical CDs
- Playlists and favourites, with M3U import and export
- Stream to browsers on the home network
- Choose where sound comes out: this device, or the host's speakers
- "About" page listing every third-party library and licence

**Later:** lyrics (LRC), volume levelling and listening history (all three built); online cover lookup (built, only when asked); tag editing, online tag lookup, native mobile apps, synchronised multi-room playback.

**Not planned:** video, cloud storage, accounts, access from outside the home.

**Music files are read-only unless a person asks.** Scanning and playing never edit, move or rename them. Only the "File health" page does (`src/core/health.h`), and only on the host: it shows a plan first, asks, writes each change down before making it, never overwrites a file, and can undo. Library data is stored separately.

## 3. Libraries

Licences were checked on 31 December 2026 against each project's repository or website, except where marked †. Recheck each one when it is added.

| Purpose | Library | Licence |
|---|---|---|
| Audio output; MP3, FLAC and WAV decoding | miniaudio | Public domain or MIT-0 † |
| Reading tags and cover art | TagLib 2.x | LGPL 2.1 or MPL; use it under MPL |
| Other formats (see section 4) | FFmpeg libraries | LGPL 2.1+ when built without GPL parts |
| Database | SQLite, through SQLiteCpp | Public domain †; MIT |
| Web server | cpp-httplib | MIT |
| JSON | nlohmann/json | MIT |
| Desktop window | webview | MIT |
| Finding the host on the network | mjansson/mdns | Public domain |
| Cover thumbnails | stb | Public domain or MIT † |
| QR code for connecting a phone | Nayuki QR-Code-generator | MIT † |
| Measuring loudness | libebur128 | MIT |
| Noticing changed files | efsw | MIT |
| Tests | doctest | MIT |
| Windows installer (a tool, not included) | NSIS | zlib/libpng |
| Interface (build tools only need Node) | Svelte, Vite, TypeScript | MIT; MIT; Apache 2.0 † |

None of these needs GPL. Conditions to respect:

- **FFmpeg:** build without `--enable-gpl` and `--enable-nonfree`, link dynamically, and supply its source and build configuration with releases. The FFmpeg currently installed on this PC is a "full" build; use it only as a development tool and never ship it.
- **TagLib:** publish any changes made to TagLib itself.
- **System web views:** Windows uses WebView2 (a Microsoft runtime that Windows 10 may need installed), macOS uses WebKit, and Linux uses the distribution's GTK and WebKitGTK packages.

**How dependencies are documented**

- `third_party/dependencies.json` records name, version, licence, source URL and purpose.
- The build generates `THIRD_PARTY_NOTICES.md` and the About page from that file.
- CI fails if a dependency has no entry or its licence is not on the approved list.

C++ libraries come through vcpkg with pinned versions. Interface packages are pinned by the npm lockfile.

## 4. Audio formats

Old CD collections often include WMA (Windows Media Player's former default) and M4A (iTunes), so both are included.

| Format | Host speakers | Other devices |
|---|---|---|
| MP3, FLAC, WAV | miniaudio | Original file |
| AAC (.m4a) | FFmpeg | Original file, converted if the browser cannot play it |
| ALAC (.m4a) | FFmpeg | Original in Safari, converted elsewhere |
| OGG Vorbis, Opus | FFmpeg | Original where supported, converted elsewhere |
| WMA | FFmpeg | Converted |

AIFF is handled like WMA.

Conversion is to FLAC, which current major browsers play. The browser reports what it supports and the server decides. Converted tracks are cached with a size limit, so seeking works normally.

DRM-protected WMA and M4P files cannot be played. The scanner will list them as protected instead of failing silently.

## 5. Library organisation

**Tables:** `folders`, `tracks`, `albums`, `artists`, `track_artists`, `genres`, `artwork`, `playlists`, `playlist_items`, `favourites`, `play_history`, `devices`, with SQLite full-text search.

**Scanning**

1. Walk the folders and compare file size and modified time with the database.
2. Read tags only for new or changed files, using several threads.
3. Write in batches so the library fills in while the scan runs.
4. Mark missing files as unavailable. An unplugged drive must not erase playlists.

**Messy tags are the main risk with old rips.** Rules:

- Group albums by album artist and title, so compilations do not split into one album per singer.
- If there is no album artist and one folder holds many artists with the same album title, treat it as a compilation.
- If tags are missing, guess from `Artist/Album/01 - Title.ext`, and mark the result as a guess.
- Merge names that differ only in capitals or spacing. Keep the original text.
- Join multi-disc sets and sort by disc, then track.
- Detect old non-Unicode tags that would otherwise show as garbled text.
- Provide a "Needs attention" view for unknown, duplicate, protected and unreadable files.

## 6. Home streaming

**Connecting a device:** the host shows a QR code, which opens the page and pairs the phone in one step, and an address with a short code to type. A device is paired once. Installed desktop copies find other hosts through mDNS when asked to look.

**Two ways to play**

- **On this device:** the server sends the track and the phone or PC plays it.
- **On the host:** the device acts as a remote control for the host's speakers.

**API outline**

| Endpoint | Purpose |
|---|---|
| `GET /api/albums`, `/artists`, `/tracks`, `/search` | Browse, in pages |
| `GET /api/tracks/{id}/stream` | Audio, with range requests for seeking |
| `GET /api/artwork/{id}?size=` | Cover images |
| `/api/playlists`, `/api/favourites` | Read and edit |
| `/api/player/*` | Control the host's playback |
| `GET /api/events` | Live playback, scan and sharing updates, as server-sent events |
| `/api/sharing/*`, `/api/library`, `/api/hosts`, `/api/health/*` | Host only: sharing, paired devices, music folders, finding other hosts, tidying the files |

**Security**

- Network sharing is off until turned on. Until then nothing listens on the network.
- The host uses one port and other devices use the next. Host-only controls do not exist on the second port.
- Other devices need a paired token, which can be revoked. Revoking also changes the pairing code.
- A person can set a password that replaces the code. Setting it revokes every token. Only a salted, slow hash of it is stored (PBKDF2, `src/server/password.cpp`). The connection is plain HTTP, so someone who can watch the network could read the password.
- Requests use track IDs, never file paths, so clients cannot ask for arbitrary files.
- The server checks the `Host` and `Origin` headers, so other websites cannot control the player.
- The program itself never contacts the internet. The host's own page may ask MusicBrainz and the Cover Art Archive for covers, after a button is pressed; its content security policy allows no other site. MusicBrainz allows one question each second.
- Traffic is plain HTTP on the home network. The router must not forward the port to the internet.

**Known limits**

- Plain HTTP means no offline mode, because browsers require HTTPS for that.
- Lock-screen controls and background playback vary between phones. Milestone 0 tests this on real devices. The first Android phone did not play from its lock screen. Chrome loses its right to play there if the sound stops between two songs, so a silent clip now plays under the music (`web/src/background.ts`). With that, it plays from the lock screen in Brave on that phone. Still to check: an iPhone.
- Playing the same song in several rooms in exact sync is a separate, difficult problem. It is not in version 1.

## 7. Code layout

```
CMakeLists.txt, CMakePresets.json, vcpkg.json
src/
  core/      library database, scanner, tags, album grouping, playlists
  audio/     decoders, output, queue, gapless playback
  server/    HTTP API, streaming, conversion, pairing, mDNS
  desktop/   window, tray icon, media keys, folder picker
  app/       startup and settings
web/         interface (Svelte + TypeScript)
tests/       C++ tests and small generated audio files
third_party/ dependency list and licence texts
packaging/   installers and packages for each system
vcpkg/       audio-only FFmpeg build
docs/        this plan
```

`core` and `audio` do not depend on `server` or `desktop`. That lets them be reused in an Android or iOS app. A `--headless` option runs the host without a window, for an always-on machine.

## 8. Milestones

Each one ends with something that can be run and checked.

| # | Build | Done when |
|---|---|---|
| 0 | **Prove the risky parts.** Project setup, CI for three systems, a window showing a page, one FLAC playing natively, the same file streaming to a phone | It works on Windows and builds on macOS and Linux; seeking and locked-screen playback have been tried on a real phone |
| 1 | **Library.** Scanner, database, album grouping, artwork | A command-line scan of the real collection gives sensible albums; a second scan skips unchanged files |
| 2 | **Desktop player.** Audio engine, queue, gapless, browsing, search, playback bar | It can replace your current player for MP3 and FLAC on the host |
| 3 | **Home streaming.** Sharing switch, pairing, QR code, play on device, remote control | A phone and a second PC play different songs at once; an unpaired device is refused |
| 4 | **Everyday features.** Playlists, favourites, M3U, FFmpeg formats and conversion, media keys, tray, folder watching, keeping the host awake while it streams | WMA and M4A files play on the host and on a phone |
| 5 | **Version 1 release.** Installers, About page, licence checks, user guide | A clean Windows, macOS and Linux machine can install and run it |
| 6 | **Later.** Lyrics, even volume, history, tag editing, mobile apps | Chosen after using version 1 |

Milestone 0 comes first because its results could change the design. If phone browsers stop playing when locked, a small Android app moves up the list.

**Testing:** unit tests for album grouping, filename guessing and the queue; API tests for seeking, pairing and path safety; generated test tones in every format, so no copyrighted music enters the repository; CI on Windows, macOS and Linux.

## 9. Build tools on this PC

Visual Studio Community (folder version 18), its bundled CMake, Ninja and Node.js are installed. CMake is not on the PATH, so build from the Visual Studio developer prompt or add it. Visual Studio also includes vcpkg. macOS and Linux builds can run in GitHub Actions, but sound, windows and installers need checking on real machines.

## 10. Questions to settle

1. **Collection:** roughly how many tracks, and which file types? If much of it is WMA, FFmpeg support moves into milestone 2.
2. **Host:** will it be this PC, or an always-on machine such as a NAS or Raspberry Pi? That decides how early headless mode is needed.
3. **Phones:** iPhone, Android or both? This decides what to test in milestone 0.

## Sources

- [OFPlayer](https://ofplayer.org/zh) and its [community edition](https://github.com/Oakflat/OFPlayer-tauri-community)
- [TagLib](https://taglib.org/), [FFmpeg licence guidance](https://www.ffmpeg.org/legal.html), [Qt licensing](https://doc.qt.io/qt-6/licensing.html)
- [miniaudio](https://github.com/mackron/miniaudio), [cpp-httplib](https://github.com/yhirose/cpp-httplib), [webview](https://github.com/webview/webview), [mdns](https://github.com/mjansson/mdns)
- [MDN: audio codec support](https://developer.mozilla.org/en-US/docs/Web/Media/Guides/Formats/Audio_codecs), [MDN: service workers](https://developer.mozilla.org/en-US/docs/Web/API/Service_Worker_API)
