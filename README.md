# Media Deck for M5Stack CoreS3

Media Deck turns an M5Stack CoreS3 into a standalone touchscreen remote for music on your local network. It finds Google Cast and UPnP/DLNA speakers on its own, shows artwork and timing, and controls playback and volume over Wi-Fi. With an optional Spotify link it adds Spotify Connect control, your playlists and Liked Songs, catalog search, and voice search through Groq. After setup the CoreS3 runs on its own, with no computer attached.

| Now playing | Volume controls | Spotify view |
| --- | --- | --- |
| <img src="docs/screenshots/home.png" width="260" alt="Fullscreen artwork player with title, artist, progress and playback controls"> | <img src="docs/screenshots/volume.png" width="260" alt="Mute, minus, level, and plus in the top bar"> | <img src="docs/screenshots/spotify.png" width="260" alt="Spotify Playing page with cover, output, and playback controls"> |
| **Search keyboard** | **Search results** | **Brightness settings** |
| <img src="docs/screenshots/keyboard.png" width="260" alt="Search keyboard with a typed query and a microphone button"> | <img src="docs/screenshots/search.png" width="260" alt="Spotify catalog results showing artists and playlists"> | <img src="docs/screenshots/settings.png" width="260" alt="Brightness slider and Dim, Default, and Max presets"> |

Each screenshot shows the full CoreS3 display at 2× scale. Album art and track names belong to their respective owners.

## What you need

- An [M5Stack CoreS3](https://docs.m5stack.com/en/core/CoreS3) and a USB-C data cable.
- A 2.4 GHz Wi-Fi network shared with your speakers. Discovery uses multicast, so the CoreS3 must be on the same local network.
- A Mac with Python 3 and the Arduino CLI, which Arduino IDE 2 includes. The scripts are tested on macOS. They should also work on Linux, but Windows isn't supported because the USB scripts use POSIX serial calls. The USB setup scripts use only Python's standard library.
- Optional: a Spotify Premium account for Spotify features, and a free [Groq API key](https://console.groq.com/keys) for voice search.

## Quick start

1. **Install the ESP32 toolchain.** In Arduino IDE's Boards Manager, install **esp32 by Espressif Systems** version **3.3.5**. With the standalone CLI, run:

   ```sh
   arduino-cli core install esp32:esp32@3.3.5 --additional-urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```

2. **Add the libraries.** Unzip these exact versions into `.build/libraries/` in this checkout, one folder per library:
   - [M5Unified 0.2.11](https://github.com/m5stack/M5Unified/archive/refs/tags/0.2.11.zip)
   - [M5GFX 0.2.18](https://github.com/m5stack/M5GFX/archive/refs/tags/0.2.18.zip)
   - [ArduinoJson 7.4.2](https://github.com/bblanchon/ArduinoJson/archive/refs/tags/v7.4.2.zip)

3. **Build.** On macOS the script finds Arduino IDE's CLI and data folder automatically. Elsewhere, set `ARDUINO_CLI` to your `arduino-cli` and `ARDUINO_TOOLCHAIN_DATA` to its data folder, usually `~/.arduino15` on Linux.

   ```sh
   scripts/firmware build
   ```

4. **Flash.** Connect the CoreS3 over USB and find its serial port, for example `/dev/cu.usbmodem101` on macOS or `/dev/ttyACM0` on Linux.

   ```sh
   scripts/firmware flash /dev/cu.usbmodem101
   ```

5. **Set up Wi-Fi.** On the CoreS3, tap **Set up Wi-Fi**, pick your network, type its password on the on-screen keyboard, and tap **Join**. The network is saved only once it connects.

   You can also send a network over USB instead: copy `.env.example` to `.env`, fill in `WIFI_SSID` and `WIFI_PASSWORD`, and run the command below. The CoreS3 adds it to its saved networks and restarts. `.env` is ignored by Git.

   ```sh
   python3 scripts/provision-media.py /dev/cu.usbmodem101
   ```

6. **Optional: link Spotify and set up voice search** as described in [Spotify on the CoreS3](#spotify-on-the-cores3) and [Search Spotify](#search-spotify).

Cast and DLNA speakers appear within a few seconds. Unplug the computer whenever you like; the CoreS3 only needs USB power from then on.

## Using Media Deck

One receiver fills the 320 × 240 display, with a playing receiver selected by default. When more than one receiver is available, dots under its name show your position. Swipe left or right to switch, or tap the name to go to the next one. The next receiver's page follows your finger; let go early to stay put. A manual selection stays visible while the receiver is available.

Artwork fills the display behind a dark gradient. It loads in the background, so the controls keep working until it appears. The large title can wrap onto two lines. Titles, artists, and device names can use Latin, Cyrillic, Greek, Japanese, Chinese, and Korean characters. Emoji are left out, and characters from other scripts, such as Arabic or Thai, show as boxes. Elapsed time and time remaining appear when the receiver supplies reliable timing. When the receiver supports seeking, drag along the progress bar and let go at the new position. Pull your finger away from the bar to cancel. Each player exposes the play, pause, and track skip controls available for its current source. When you tap **Play**, the display responds immediately and gives a waking Cast or UPnP speaker about four seconds to confirm playback. A tapped **Next** or **Previous** button shows three dots while the command is pending. A heart appears for Google Cast apps that advertise a Like action.

The top bar shows Wi-Fi signal bars on the left, like a phone's signal indicator, followed by the receiver name. On the right are the Spotify logo, a speaker button, and the gear. Tap the Spotify logo to open Spotify. When the receiver supports volume or mute, tap the speaker button to show mute, **−**, the level, and **+** in place of the receiver name. Volume steps are 5 percentage points; hold **−** or **+** to keep going. The controls hide again 5 seconds after the last volume tap. Every control lights up while you touch it, and sliding your finger off cancels the tap.

Tap the gear on the main screen to open **Settings**:

- **Brightness:** drag the slider for a live preview, or use **Dim**, **Default**, or **Max**.
- **Wi-Fi:** shows the connected network and up to 5 saved networks. Tap **Add** to scan and join another network, or **Forget** twice to remove one. At startup the CoreS3 first tries the network it used last. When that network is missing, or the current one disappears, it joins the strongest saved network in range.
- **Screen standby:** how long the screen stays on without playback or touch: 15 or 30 minutes, 1 or 2 hours, or never.
- **Sounds:** the level of the [chimes](#chimes): **Off**, **Soft**, **Gentle** (default, 28%), or **Clear**. Tapping a level plays a sample.
- **Accounts:** whether Spotify is linked, the default Spotify output, and the Groq voice key. **Unlink** (Spotify) and **Forget key** (Groq) ask for a second tap. Unlinking restarts the CoreS3.
- **Software:** the firmware version, network address, and free memory, plus [updates over Wi-Fi](#updates-over-wi-fi).

Settings are kept across restarts.

With Spotify linked, the screen goes into standby after 30 seconds with no local renderer or available Spotify Connect output. The CoreS3 keeps discovery running and wakes when an output appears. Tap the screen to wake it manually.

When nothing is playing, the screen sleeps after 60 minutes without playback or touch, even without Wi-Fi or a receiver. Change the time or turn this off under **Settings > Screen standby**. While the screen sleeps, receivers are polled less often and artwork isn't downloaded. Tap the screen to wake it at the saved brightness.

## Chimes

The built-in speaker plays a short, quiet chime of its own for each of these events:

- **Player found:** the first speaker or Spotify output appears after startup, or one returns after at least 20 seconds with none available. This also plays when an output wakes the screen.
- **Wake:** you tap the sleeping screen.
- **Wi-Fi lost** and **Wi-Fi back:** the connection has been down for 8 seconds, and later returns. Shorter drops are silent.
- **Saved:** a track is added to Liked Songs.
- **Problem:** a control you tapped didn't work.

Wi-Fi chimes stay silent while the screen sleeps, and after that until you touch it or a player is found. No chime plays while voice search is recording.

## Updates over Wi-Fi

Builds made from a GitHub clone check that repository's latest release 2 minutes after startup and then once a day. When a newer release exists, **Settings** shows **Update available**. Open **Settings > Software**, tap **Install update**, and tap again to confirm. The CoreS3 downloads the firmware, checks it, installs it, and restarts.

Only firmware signed with the project's private key can be installed:

- The CoreS3 never listens for updates. It only fetches the release over HTTPS from GitHub, and installing needs two taps on its own screen.
- Each release carries `media-deck.bin.sig`, an ECDSA P-256 signature of the exact firmware image. The public key is compiled into the firmware (`MediaDeck/UpdateKey.h`), and an image that doesn't match it is discarded before it can boot.
- A new build starts on probation. If it restarts before it has joined Wi-Fi and run for 30 seconds, the CoreS3 goes back to the previous build.

A build made without a GitHub `origin` remote shows that it can't update over Wi-Fi. Set `MEDIADECK_UPDATE_REPO=owner/name` when building to use another repository.

### Signing releases

Create the signing key once. It's written to `.keys/update-signing-key.pem` in this checkout (or `$MEDIADECK_SIGNING_KEY`), which Git ignores, and the matching public key goes into `MediaDeck/UpdateKey.h`. Back up the private key: without it, devices in the field can't accept new releases, and anyone who has it can sign firmware they will accept.

```sh
scripts/update-key create
```

To publish a release, create an environment named `prod` in the GitHub repository (**Settings > Environments**) and add the private key to it as a secret named `MEDIADECK_SIGNING_KEY` (the whole PEM file). Only the release job uses that environment. Then push a version tag:

```sh
git tag v1.2.0
git push origin v1.2.0
```

The release workflow runs the host tests, builds the firmware with the tag as its version, signs it, and publishes a release with three files:

- `media-deck.bin` and `media-deck.bin.sig`: the update that CoreS3 devices download.
- `media-deck-full.bin`: a complete flash image for installing without a build (see [Install a release](#install-a-release)).

Signing fails, and nothing is published, if the secret doesn't match `MediaDeck/UpdateKey.h`. To sign by hand instead, build with `MEDIADECK_VERSION=v1.2.0 scripts/firmware build`, copy `.build/media-qspi/MediaDeck.ino.bin` to `media-deck.bin`, run `scripts/update-key sign media-deck.bin`, and attach both files to a release named after the tag.

Drafts and prereleases are ignored. Versions compare by their numbers, so a device on `v1.2.0` installs `v1.10.0`.

### Install a release

To install without the toolchain, download `media-deck-full.bin` from the [latest release](../../releases/latest) and write it with [esptool](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/):

```sh
esptool --chip esp32s3 --port /dev/cu.usbmodem101 write_flash 0x0 media-deck-full.bin
```

The full image replaces the whole flash, including saved Wi-Fi networks and the Spotify link. Then continue from step 5 of the [quick start](#quick-start). Later releases install over Wi-Fi.

## Receiver support

The CoreS3 discovers Google Cast and UPnP/DLNA media renderers on the local network and sends supported commands directly over Wi-Fi. It also downloads and renders artwork on the device. Once flashed and provisioned, the display can run with the programming computer disconnected.

- **Google Cast** uses mDNS and Cast V2. Controls depend on the receiver app's advertised capabilities.
- **UPnP / DLNA** uses SSDP and AVTransport. The JBL Authentics 500 exposes Spotify Connect playback over this interface even when Cast has no media session. Media Deck checks position samples and can estimate elapsed time after an observed track change. Approximate time is marked with a tilde.

When Spotify is linked, the main screen uses Spotify timing and transport controls if the active Spotify device and track match the local renderer. It uses direct LAN volume control when the renderer supports it. Artwork hosted online requires internet access from the display. For HTTPS artwork the firmware synchronizes its clock and uses the ESP32 certificate bundle.

## Development

Use the `media-diagnostics` target for display work. It adds USB screenshots (`FRAME`), simulated touch (`TAP x y`, or `TOUCH x y` to press and move a finger until `TOUCH UP`), placeholder receivers (`DEMO 1` to `DEMO 3`, `DEMO 0` to remove them), chimes (`CHIME 1` to `CHIME 6`), and drawing times and extra Spotify and voice details in `STATE`. Reinstall the normal build when you're done.

```sh
scripts/firmware build media-diagnostics
scripts/firmware flash /dev/cu.usbmodem101 media-diagnostics
```

Run the host-side tests after changing code that they cover: parsing, timers, chimes, and text fitting. They use your computer's C++ compiler, so no CoreS3 is needed.

```sh
scripts/test
```

GitHub Actions runs the host tests and builds both firmware targets for every push to `main` and every pull request (`.github/workflows/ci.yml`). It fails on compiler warnings in `MediaDeck/`. To check them yourself, run `MEDIADECK_WARNINGS=error scripts/firmware build`.

Both builds answer `HELLO`, `STATUS`, and `STATE` over USB at 115200 baud. `STATE` includes free internal RAM, which TLS connections use heavily, and the running firmware slot.

To test an update without publishing a release, serve a folder with a signed `media-deck.bin` and `media-deck.bin.sig` over HTTP on your network and send `UPDATEFROM http://your-computer:8000/folder` to a diagnostics build. **Settings > Software** then offers that build. The signature check still applies.

Text and icons are drawn from generated files:

- `MediaDeck/Fonts.h`: antialiased Latin, Greek, and Cyrillic in four sizes of Inter. Regenerate it on a Mac with the variable font from an [Inter 4 release](https://github.com/rsms/inter/releases): `swift scripts/generate-masks.swift fonts InterVariable.ttf MediaDeck/Fonts.h`.
- `MediaDeck/Icons.h`: the icons, drawn by the same script. Regenerate it with `swift scripts/generate-masks.swift icons MediaDeck/Icons.h`.
- `MediaDeck/WideFonts.h`: Japanese, Chinese, and Korean bitmaps from the /efont/ set in M5GFX. Regenerate it with `python3 scripts/generate-wide-fonts.py`.

## Spotify on the CoreS3

Tap the Spotify logo, then **Devices**, to see available Spotify Connect outputs for the linked account. The list refreshes automatically while open. Tap a device to select it and transfer any active session. The CoreS3 remembers the selected device as the default output, even after a restart. A playlist or saved track starts on the default output when it's available, otherwise on the active device or the only available device. If there are multiple idle devices, choose one first. Clear the default under **Settings > Accounts**.

Flick up or down, or tap **More** and **Back**, to turn the pages of **Playlists** and **Liked**. Selecting a playlist starts its Spotify context. Selecting a saved track plays it and the tracks after it on the current page. Tap the heart to add the track to Liked Songs. A green heart means it is saved. Tap it again to remove the track. Tap the artwork or its **QR code** button on the **Playing** screen to open the current track's Spotify link as a QR code. Spotify audio plays on the chosen Connect output.

To link the display, create a **Web API** app in the [Spotify Developer Dashboard](https://developer.spotify.com/dashboard) with a Premium account. Add the exact redirect URI `http://127.0.0.1:8767/callback` and copy its public Client ID. Then connect the flashed display by USB and run:

```sh
python3 scripts/authorize-spotify.py /dev/cu.usbmodem101 --client-id YOUR_CLIENT_ID
```

Open the link printed by the script and approve the requested permissions. Copy the full final browser address into the script's hidden prompt. The loopback page is intentionally unavailable because the script does not open a listening port. Share the redirect URL only with that local prompt. The script sends the refresh token directly over USB and the CoreS3 stores it in its own preferences. The CoreS3 needs internet access to refresh authorization and use the Spotify API after setup.

To unlink, run the same script with `--forget` in place of the Client ID option. You can also revoke access in your [Spotify account's Apps page](https://www.spotify.com/account/apps/).

The Playing view also shows podcast episodes. Spotify can limit Devices, catalog search, library, or playback requests independently. The display shows the retry time when Spotify asks it to wait. If it says **Spotify denied access**, check the Spotify app and account permissions. [Spotify rate limits](https://developer.spotify.com/documentation/web-api/concepts/rate-limits) · [Development Mode quotas](https://developer.spotify.com/documentation/web-api/concepts/quota-modes)

## Search Spotify

Tap the magnifying glass in the lower-left corner of the main screen or Spotify's **Playing** screen. The keyboard opens right away; hold its delete key to erase quickly. Scroll through the mixed results and tap a song, album, artist, or playlist to play it on the selected output. **Back** returns to the screen you opened Search from, even while the keyboard is open or a result is starting.

For voice search, create a key from the [Groq API keys page](https://console.groq.com/keys). With the CoreS3 connected over USB, run the command below with its serial port and enter the key at the hidden prompt. The firmware stores the key on the CoreS3.

```sh
python3 scripts/provision-voice.py /dev/cu.usbmodem101
```

Tap the microphone to start recording. Tap the up arrow to send, or wait for the **10-second** countdown to finish. The CoreS3 sends the clip directly to Groq and searches Spotify with the transcript. Clips that are too quiet, or that Groq marks as having no speech, show **No speech heard** instead of searching. When Groq asks the display to wait, the microphone stays unavailable until the wait ends. Tap the query field to correct the text and search again. Use `--forget` with the setup command to remove the Groq key.

## Maintainer notes

See [AGENTS.md](AGENTS.md) for the code map, hardware checks, and milestone commit workflow.

## License

Media Deck is released under the [MIT License](LICENSE). The embedded fonts keep their own licenses: [Inter](MediaDeck/fonts/INTER.txt) and [/efont/](MediaDeck/fonts/EFONT.txt). The Arduino libraries you install keep theirs.
