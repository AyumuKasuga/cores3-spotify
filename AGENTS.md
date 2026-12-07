# Media Deck maintainer guide

Media Deck is the standalone firmware for the M5Stack CoreS3. It runs discovery, artwork, Spotify control, and the touchscreen on the device. Keep the laptop limited to building, flashing, and one-time USB provisioning.

## Code map

- `MediaDeck/Display.cpp` owns rendering order, touch routing, screen standby, and USB state reports.
  Each screen draws in its own file: `PlayerView.cpp` (main screen and top bar), `SpotifyView.cpp`, `SearchView.cpp`, and `SettingsView.cpp`.
  `Ui.h` declares the shared display state, and `UiKit.cpp` holds the canvas, fonts, and drawing primitives. `Keyboard.cpp` is the on-screen keyboard shared by Search and Wi-Fi passwords.
- `MediaDeck/Network.cpp` discovers and polls LAN receivers. `CastLan.cpp` and `Upnp.cpp` handle their protocols.
- `Markup.cpp` (XML, URL, and UPnP text) and `SpotifyParse.cpp` (Spotify responses and failure reasons) hold pure parsing code. Keep them free of networking, FreeRTOS, and `millis()` so `scripts/test` can compile them on a computer against the `String` stand-in in `tests/host/`.
- `MediaDeck/Spotify.cpp` handles Spotify authorization, playback state, Connect outputs, and library commands. `Lan.cpp` owns the HTTP transport, including the Spotify task's single keep-alive TLS connection, and `LocalArt.cpp` owns the shared artwork cache.
- `MediaDeck/Voice.cpp` captures and transcribes on its own task. Start capture only on the mic tap and stop it on send, cancel, or the 10-second limit. Send the clip only to Groq.
- `MediaDeck/Updater.cpp` checks GitHub releases and installs signed firmware over Wi-Fi; `UpdateView.cpp` is its Settings panel. `Release.cpp` (release JSON and version comparison) is host-tested like the parsers.
- `scripts/firmware` builds and flashes the normal or diagnostic firmware. It writes the ignored `MediaDeck/BuildInfo.h` with the version (`git describe`, or `MEDIADECK_VERSION`) and the update repository (the `origin` GitHub remote, or `MEDIADECK_UPDATE_REPO`). USB helpers in `scripts/` configure Wi-Fi, link Spotify, and provision a separate Groq key.
- `.github/workflows/ci.yml` runs `scripts/test` and builds both targets. `release.yml` publishes signed releases from `v*` tags using the `MEDIADECK_SIGNING_KEY` secret of the `prod` environment; both install the toolchain through `.github/actions/toolchain`, so change versions there and in the README together.
- [Voice and catalog search notes](docs/voice-search.md) record the design, provider tradeoffs, and hardware checks. Recheck quotas and API restrictions when changing providers or endpoints.

## Behavior to preserve

- The fullscreen artwork player and Spotify Playing view both route Spotify controls to the matching active session. Use the local receiver for volume when available. Require a unique metadata match when Spotify sends an opaque device name. Never carry progress across tracks.
- `Feedback.cpp` shows a tapped control's result at once and reapplies it to newer frames until the command settles. Track skips show a pending indicator and take their progress from playback updates. A failed command undoes any predicted change and shows a toast with the reason from `SpotifyProblem` or `CommandResult`. Rapid volume taps coalesce into one follow-up command instead of being dropped.
- Spotify mutation requests with empty POST or PUT bodies need an explicit zero content length. Accept success throughout the HTTP 2xx range. The heart acts on the displayed track URI and toggles the saved state.
- Keep Spotify API cooldowns scoped to the affected request group. Honor `Retry-After` and distinguish denied access, rate limits, and Development Mode quota responses. Token refresh has its own cooldown for every failure, and a revoked refresh token stops refreshing until Spotify is linked again.
- Linking doesn't request `user-read-private`, so `/search` rejects `market=from_token` with 403 "Insufficient client scope". Use that parameter only where it is verified, currently `/me/player`. The Library group is rate-limited on its own, so check the saved state on track changes and at most every 2 minutes.
- TLS sessions use about 40 KB of internal RAM each. Keep at most 2 Cast connections, and release the Spotify connection when idle or while the screen sleeps. `STATE` reports internal heap figures for checking this on the device.
- No-output standby requires successful confirmation of no Spotify outputs and no local receiver. Discovery stays active while the screen sleeps. Wake restores the saved brightness.
- Wi-Fi keeps up to 5 networks, most recent first, in the `mediadeck` preferences under `networks` (`WifiList.cpp`). Older builds' single `config` entry is read and replaced on the next save. Only the network task calls the Wi-Fi driver; the display sends scan, join, and forget requests and reads `wifiState()`. A network picked on the display is saved only after it connects, and a failed join returns to the saved networks at once.
- The Spotify output selected on the Devices page is stored as `output` in the `mediadeck-spot` preferences and preferred for playback when Spotify lists it.
- After 60 minutes (or the Screen standby setting) without playback or touch, idle standby stays asleep until a touch, with or without Wi-Fi or an output. Keep this timer separate from the automatic wake used when an output returns. While asleep, the network task skips artwork and polls UPnP every 5 seconds.
- The normal build supports USB `HELLO`, `STATUS`, and `STATE`. Use the `media-diagnostics` target for `FRAME`, `TAP`, `SWIPE`, vertical search `DRAG`, `HOLD dx` (freeze a horizontal drag for `FRAME`), `DEMO n` (add up to 3 placeholder receivers), and `UPDATEFROM url` (offer a signed build from a LAN HTTP folder). Leave the normal build installed after device testing.
- Updates are pull-only: fetch the latest release from GitHub over HTTPS with certificate validation, never open a listening port, and install only after two taps on the device. Every image must match its ECDSA P-256 signature against the public key in `UpdateKey.h` before `Update.end()`. Keep the private key (`scripts/update-key`, in the ignored `.keys/`) out of Git. Pause the Spotify task during an install to free TLS memory.
- A new build boots on probation (`verifyRollbackLater`) and is marked valid only after 30 seconds with Wi-Fi connected; a reset before then returns to the previous slot. Keep the `app3M_fat9M_16MB` partition scheme so both OTA slots stay 3 MB.
- Wi-Fi credentials live in the ignored `.env`. Spotify refresh tokens live in the CoreS3 preferences. Keep credentials, generated builds, diagnostics, and logs out of Git.

## Verification and Git

1. Use the build commands and dependency versions in [README.md](README.md). Run `scripts/test` and `scripts/firmware build` for firmware changes, and add host tests when you change parsing and verify affected behavior on the CoreS3 when available. Record what you verified and what remains untested.
2. Update the README when setup or user-facing behavior changes. Update this guide when architecture, invariants, verification, or maintenance conventions change.
3. Make a local Git commit as soon as a feature works or a milestone is verified. Stage only changes for that milestone, check `git diff --cached --check`, and use a descriptive commit subject. A task may produce several milestone commits. Leave unrelated user changes unstaged and keep earlier commits intact.
4. Confirm the commit and report its short hash. Push or publish only when the user asks.
