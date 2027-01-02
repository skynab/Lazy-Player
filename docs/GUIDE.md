# Lazy Player guide

Lazy Player plays the music files on your computer, and lets phones and other computers in your home play them too. It only reads your music, and never changes, moves or renames a file unless you ask it to under **File health**.

## Installing

### Windows 10 and 11

Run `LazyPlayer-…-windows-setup.exe`. It installs for you only, so no administrator password is needed. To update later, run the newer setup file; your library stays.

Lazy Player is not signed with a paid certificate, so Windows may say "Windows protected your PC". If you downloaded it from the project's own page, choose **More info**, then **Run anyway**.

If a message says that WebView2 is missing, follow the address it shows. Windows 11 and most copies of Windows 10 already have it.

### Mac

Open the `.dmg` file and drag Lazy Player to your Applications folder. The first time, macOS will refuse to open it, because it is not registered with Apple. Open **System Settings**, **Privacy & Security**, scroll down and choose **Open Anyway**.

### Linux

For Ubuntu 24.04 and its relatives: `sudo apt install ./LazyPlayer-….deb`

## First steps

1. Open **Music folders** and choose the folder that holds your music.
2. Wait for the scan. A large collection can take a few minutes the first time. You can already play what has been found.
3. Open **Albums** and play something.

If your folders are tidier than the information inside the files, use **Folders** to browse them as they are on the disk.

New and changed files appear by themselves after a few seconds. Network drives do not always report changes, so use **Scan again** for those.

Lazy Player uses your browser's language if it has it, and English if not. To choose another, use the list at the end of the menu. Each device has its own choice.

## Playing

- Click a song to play it and the songs after it. **Next** plays a song after the current one; **Add** puts it at the end of the queue.
- The heart marks a favourite. The **…** button has more, such as adding the song to a playlist.
- The space bar plays and pauses. So do the media keys on your keyboard, which also work while another window is in front.
- The queue and your place in it are kept when you close Lazy Player.

Lazy Player plays MP3, FLAC, WAV, AIFF, M4A (AAC and Apple Lossless), Ogg, Opus and WMA. It cannot play copy-protected files, such as songs bought long ago from iTunes or Windows Media shops.

### Even volume

Old CDs are often much quieter than newer ones. On the **Queue** page, set **Even volume** to **Between albums** to play every album at a similar level, or to **Between all songs** to do the same for each song. The first keeps the quiet and loud songs of an album as they were meant to be.

Lazy Player measures each song once, in the background, while this is on. A large collection can take an hour or more; songs you are about to play are measured first. Your files are not changed. An iPhone does not let web pages change the volume, so this has no effect on music played on an iPhone.

### Lyrics

Click the cover at the bottom left to see what is playing, with its lyrics. Lazy Player finds them in the song's own tags, or in a file with the same name that ends in `.lrc`, such as `01 - Song.lrc` beside `01 - Song.mp3`. If the lyrics have times, they follow the music, and clicking a line jumps to it.

### History

**History** lists what was played recently and most often, on any device. A song counts once half of it, or four minutes, has played. The list stays on the computer that holds the music, where you can also clear it. Paired devices can see it.

## Playlists

Make a playlist on the **Playlists** page, or with the **…** button beside a song. To bring in playlists from another program, save them there as M3U files and use **Import a playlist file** on the computer that holds the music. Songs are matched by file and folder name, so lists from an old computer usually work.

## Phones and other computers

1. On the computer that holds the music, open **Other devices** and choose **Turn sharing on**.
2. If Windows asks about the firewall, allow **private networks**.
3. On a phone, point the camera at the QR code. On a computer, open the address shown and type the code.

Each device needs the code only once. To stop a device, remove it on the same page.

To use a password of your own in place of the code, set one under **Password** on the same page. Every device then has to enter it before it can connect, also after scanning the QR code. Setting or changing the password disconnects all devices that were paired before. A device that you remove can come back if its user knows the password, so change it to keep them out. If you forget it, just set a new one.

On the **Queue** page, choose where the sound comes out: the device in your hand, or the speakers of the computer that holds the music. With the second choice, the phone is a remote control.

With **This device** chosen, music keeps playing when you lock the phone, and the lock screen shows the song with its buttons. As a remote control, the phone shows nothing on its lock screen. On an Android phone, the **Queue** page can also keep the screen on while music plays. That uses more battery.

On Windows, closing the window while sharing is on leaves Lazy Player running beside the clock, so that others can keep listening. Right-click its icon and choose **Quit** to stop it.

To have your music ready whenever the computer is on, tick **Start Lazy Player when I sign in to Windows** on the **Other devices** page. It then opens beside the clock, without a window. Click its icon to open it.

### If a device cannot connect

- Both must be on the same network. Guest networks and mobile data do not work.
- On Windows, your home Wi-Fi must be set to **Private**: open **Settings**, **Network & internet**, then your network's properties.
- The computer that holds the music must be awake.
- If its address has changed, scan the QR code again.

### Staying safe

Use sharing on your home network only. The connection is not encrypted, so do not use it on public Wi-Fi, and do not let your router forward it to the internet.

## Fixing a messy library

- **An album is split, or under the wrong artist.** The tags inside the files disagree. Songs belong together when they have the same album and the same "album artist". **Clean up artist and album names** under **File health** can correct different spellings. For anything else, use a tag editor; Lazy Player notices the change.
- **Names look wrong or are missing.** See **May need a look** under **Music folders**. It lists files with missing or damaged information, and songs that are there twice.
- **An album has no cover.** Under **Music folders**, choose **Look for covers online**, or choose a picture of your own. Lazy Player keeps these in its library and does not change your music folder. You can also put a picture named `folder.jpg` in the album's folder yourself; that one is always used first.

## File health

**File health**, in the menu of the computer that holds the music, can tidy the files themselves. Phones and other computers do not have it. Every tool first shows a list of what it would do. Nothing is changed until you have looked at the list, unticked what you want to keep as it is, and agreed.

- **Remove duplicates** finds songs that are on the same album more than once and keeps the best copy. Exact copies are ticked; the same song in another quality is not, so that you can check. The others go to a folder named `Lazy Player removed files` inside your music folder. They take up space until you choose **Delete for good**.
- **Organise into folders** moves songs into folders by artist, album or genre, or into one folder. Covers and lyrics go with them. Songs with missing information stay where they are, and so do albums that would be mixed up with another of the same name.
- **Clean up file names** gives files names such as `01 - Song.mp3`.
- **Clean up artist and album names** makes different spellings the same, such as "Beatles" and "The Beatles".
- **Fill in missing information** writes the names that Lazy Player guessed from folders and file names into the files.
- **Save album covers** puts covers in the album folders as `cover.jpg`, or inside the songs, so that other programs can show them.
- **Forget missing songs** takes songs out of the library whose files are gone.

Have a backup of your music before you use these. **Undo** on the same page takes back the last change, then the one before it, also after a restart. It cannot bring back files that were deleted for good or songs that were forgotten. Playlists, favourites and the history follow files that are moved here.

On Windows, a song that is playing cannot be changed. Stop the music first.

## Your data

The library, playlists and paired devices are kept apart from your music:

- Windows: `%LOCALAPPDATA%\Lazy Player`
- Mac: `~/Library/Application Support/Lazy Player`
- Linux: `~/.local/share/Lazy Player`

To move to another computer, close Lazy Player and copy this folder. Playlists remember where each file is, so your music must be in the same place there. If it is not, export your playlists first and import them on the new computer.

Lazy Player uses the internet only when you choose **Look for covers online**. It then sends the names of the artists and albums that have no cover to MusicBrainz and the Cover Art Archive, two free public collections, and nothing else.

## Removing Lazy Player

On Windows, use **Settings**, **Apps**. Your library and playlists are kept unless you tick the box to delete them. On a Mac, delete the app. On Linux, use `sudo apt remove lazyplayer`. Your music is not touched.
