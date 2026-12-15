# Netsix for PS5 · v0.2.3

[Download the latest Netsix installer](https://github.com/Bentley734/Netsix/releases/latest/download/install-netsix.elf) · [Release history](https://github.com/Bentley734/Netsix/releases) · [Launch screen gallery](docs/splashes.png)

## Description

Watch movies and TV from your Plex Media Server on the iFruit phone. Netsix uses official FruitBasket 0.2.9 for video display and TV audio. It keeps the earlier Plex Video folder name, `plexvideo`, so upgrades can read an existing connection and watch positions.

Choose a library, browse episodes or pick up where you left off with Continue Watching. Choose the stream quality and volume, then customize the colors and home icon. Playback updates your Plex watch history.

## App icons in v0.2.3

Choose an icon in **Settings → App icon**. Netsix restores your previous icon choice if you saved one before v0.2.2. New installations start with **Match theme**. You can also pin any of the eight icons independently of the wallpaper.

| Library | Episode selection | Settings |
| :---: | :---: | :---: |
| ![Plex libraries and Continue Watching](docs/netsix-library.png) | ![Episode list with a saved time beside Resume](docs/netsix-browse.png) | ![Theme, app icon, video quality and volume controls](docs/netsix-settings.png) |

*FruitBasket SDK previews with sample library data.*

## Install or upgrade

1. Close the game, stop the current FruitBasket session and back up `/data/fruitbasket/apps/plexvideo/` if it exists.
2. [Download `install-netsix.elf`](https://github.com/Bentley734/Netsix/releases/latest/download/install-netsix.elf) and run it with your usual ELF loader. For an FTP install, use the manual steps below instead.
3. Keep your working Netsix or Sixify connection. If you need a new connection, follow **Plex setup** below.
4. Start [official FruitBasket 0.2.9](https://github.com/hadobedo/FruitBasket/releases/tag/v0.2.9) with **App audio** enabled. Launch the game and open **Netsix** on the phone. Choose **Refresh** after changing the connection.

### Manual FTP install

Use the three files from `build/` after a standalone build. To extract the same three files from a downloaded installer, open the source folder with Python 3 and the [FruitBasket 0.2.9 SDK](https://github.com/hadobedo/FruitBasket/releases/tag/v0.2.9) available. Replace `<FruitBasket-sdk>` with the path to the directory containing `sdk/`.

```text
python extract_ftp.py install-netsix.elf --fruitbasket <FruitBasket-sdk>
```

The extractor writes to `FTP/`. Upload only `app.elf`, `app.json` and `icon.bc7` to `/data/fruitbasket/apps/plexvideo/`. Keep `continue-watching.dat`, `plex.txt` and all existing preferences. Turn off any sync option that deletes unmatched files. Continue with step 3 above.

## Plex setup

Copy `plex.txt.example` to `/data/fruitbasket/apps/plexvideo/plex.txt` only for a new connection. Enter the direct server URL including its port and your Plex token. Keep the file private. Use an address reachable from the PS5, without a web player path or query string. Redirects are disabled. HTTPS uses the console's certificate checks. Use HTTP only on a trusted home network because the connection is unencrypted.

Netsix checks these paths in order. The first existing file takes priority, even if incomplete.

- `/data/fruitbasket/apps/plexvideo/plex.txt`
- `/data/plexvideo/plex.txt`
- `/data/fruitbasket/apps/sixify/plex.txt`
- `/data/plexify/plex.txt`
- `/data/fruityfish/plex.txt`

## Watching

- Use the **D-pad** and **Cross** to browse a library, show or season. Choose **Back** to go up a level or **Libraries** to return to the start.
- The blue outline shows the current selection. Select a movie or episode, then choose **Play** or **Resume** below the list. The saved time appears next to **Resume**. Choose **Continue Watching** to find a previous session.
- Use **Pause**, **Restart**, **−10 s**, **+10 s** and the volume buttons during playback. A seek requests a new stream. Press repeatedly to skip farther. **Next Episode** appears when another episode is available. The next episode can also start automatically at the end.
- Circle returns from the player. Leaving Netsix stops video. Playback reports progress to Plex and can change your watch history. Local resume data is stored in `continue-watching.dat` in the app folder.
- Sixify pauses its music during video and can resume when video pauses or stops. Music you paused manually stays paused.

## Settings

Use **Left** and **Right** to change a setting. **Theme** updates the wallpaper and menu colors immediately. The next one-second launch screen follows that theme even if you pin a different icon.

On **App icon**, choose **Auto** for **Match theme** or select a thumbnail to pin it. The header previews your choice immediately. **The iFruit home icon updates at Netsix’s next full startup**, for example when you start a fresh FruitBasket session. Closing and reopening the phone keeps the current home icon.

**Volume** starts at 50%. **Video quality** defaults to High. High requests 640 × 360 at 2 Mbps. Standard requests 320 × 180 at 600 kbps. These are server transcode targets. FruitBasket displays up to 30 fps using a 256 × 256 texture with preserved picture proportions. Enable video transcoding on the Plex server. If playback stalls, try Standard and check the server's transcoder.

## Build and verification

The `shared/` folder includes the phone client, artwork and audio focus code. The release build uses Python 3 with Pillow and NumPy, the [FruitBasket 0.2.9 SDK](https://github.com/hadobedo/FruitBasket/releases/tag/v0.2.9), the PS5 payload SDK, LLVM with Clang and LLD, and the [PS5 media libraries](notices/README.md). Run the following from the project root on Windows. The `homebrew` path must contain `include/` and `lib/`. Use a host compiler with pthreads for the offline tests.

```text
python build_ps5.py --sdk <ps5-payload-sdk> --llvm <llvm-bin> --fruitbasket <FruitBasket-sdk> --pacbrew <homebrew>
python tests/run.py --cc <host-clang-with-pthreads> --fruitbasket <FruitBasket-sdk>
python tests/check_layout.py --fruitbasket <FruitBasket-sdk>
```

The installer is written to `build/install-netsix.elf`. Local checks use simulated phone, Plex and audio responses. The layout checks cover 264 combinations of themes, playback, icon selection and text length.

## Credits

Netsix builds on Plex Video. Thanks to [Nick’s Works (@hadobedo)](https://github.com/hadobedo) and contributors for [FruitBasket](https://github.com/hadobedo/FruitBasket) and [FruityFish, now FruityMusic](https://github.com/hadobedo/FruityMusic).

- Netsix’s HTTP client comes from FruitBasket’s networking code, adapted for FruityFish and carried over through [Plexify](https://github.com/Bentley734/Plexify).
- The BC7 video frame encoder adapts the [FruityFish cover-art encoder](https://github.com/hadobedo/FruityMusic/blob/6d6d48d7ba7c96fd8b6bf7dd3d0db2249dd330ec/src/radio/cover.c) and [Digamma](https://github.com/Bentley734/Digamma).
- [FFmpeg](https://ffmpeg.org/) handles media decoding and conversion.

See [LICENSE](LICENSE) and the [dependency notices](notices/README.md).
