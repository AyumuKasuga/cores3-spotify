# Big refactoring

> **Temporary file.** This file tracks the findings of the December 7, 2026 review and their fixes. Delete it once every item below is fixed or deliberately closed.

Status values: **Open**, **Fixed**, or **Won't fix** (with the reason).

## Bugs

### 1. Token refresh retries forever with no pause
- **Where:** `MediaDeck/Spotify.cpp`, `Spotify::token()`
- **Problem:** The refresh only waits after HTTP 429. A revoked refresh token (400/401 `invalid_grant`) or a network or TLS failure (status 0) retries on every poll: every 3 s from the Playing view and every 12 s from the output check. A dead token hits `accounts.spotify.com` indefinitely, and offline attempts block the Spotify task for several seconds each.
- **Fix:** Give every refresh failure a growing cooldown. On a confirmed `invalid_grant`, stop refreshing until Spotify is linked again, which restarts the device.
- **Status:** Fixed. Every failure now backs off from 15 s, doubling up to 8 minutes. `invalid_grant` or `invalid_client` stops refreshing until relinking. Confirmed on the CoreS3 while the transport bug below was present: retries spaced 15 s, 30 s, 60 s.

### 2. Podcast episodes show as "Nothing playing"
- **Where:** `MediaDeck/Spotify.cpp`, `Spotify::nowPlaying()`
- **Problem:** `GET /me/player` is called without `additional_types=episode`, so Spotify returns `item: null` for episodes. The title, artwork, timing and controls all disappear.
- **Fix:** Request `additional_types=episode` and use episode images when there is no album.
- **Status:** Fixed. `/me/player` requests `additional_types=episode`, and artwork falls back to episode images. Verified on the CoreS3 with a live episode: URI, title, show name, artwork, duration, advancing position, and no heart.

### 3. UPnP never re-reads the device description after the first time
- **Where:** `MediaDeck/Upnp.cpp`, `Upnp::poll()`
- **Problem:** `++failures == 3` only matches once. If the description reloads but commands keep failing, the counter passes 3 and the description is never fetched again.
- **Fix:** Use `>= 3` and reset the counter when re-describing.
- **Status:** Fixed. Uses `>= 3`, and the counter resets on every re-describe.

## Reliability risks

### 4. Internal RAM may run short with several TLS connections
- **Where:** `MediaDeck/Network.cpp` (`MaxCastConnections`), `CastLan.cpp`, all HTTPS clients
- **Problem:** This board package allocates TLS memory in internal RAM (`CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC=y`, 16 KB records), about 35–40 KB per connection. Up to 3 Cast connections stay open while Spotify, artwork and Groq connections can open at the same time. Task stacks take about 60 KB more. The likely symptom is an occasional "Spotify is offline" or "Voice service unreachable".
- **Fix:** Report internal heap figures in `STATE` so this can be measured. Lower the Cast connection limit to 2.
- **Status:** Fixed. `MaxCastConnections` is 2, and `STATE` reports `heap.internal_free`, `internal_block`, `internal_min` and `psram_free`. Measured on the CoreS3 with the JBL playing: about 100 KB internal free and 46 KB largest block. The minimum fell to 41 KB during a track change, when artwork downloads over HTTPS alongside the Spotify connection. That is enough but tight; watch `internal_min` when adding TLS users.

### 5. Cast commands can be reported as failed when they worked
- **Where:** `MediaDeck/CastLan.cpp`, `process()` and `command()`
- **Problem:** `completed` only remembers the latest response. A later response in the same read overwrites the command's own reply, so the wait times out and shows "Control unavailable".
- **Fix:** Record the result only for the request currently being awaited.
- **Status:** Fixed. Only the awaited request id records a result. Verified on the CoreS3: Cast volume down and up on the JBL both reported success, and the volume returned to 15.

### 6. Silence still goes to Groq
- **Where:** `MediaDeck/Voice.cpp`, `runVoice()`
- **Problem:** A clip passes if any single sample exceeds 100, which mic noise always does. Whisper often returns made-up text such as "Thank you." for silence, and the firmware then searches Spotify for it.
- **Fix:** Require a minimum loudness (RMS) across several 50 ms windows. Request `verbose_json` at temperature 0 and drop transcripts whose segments all have a high `no_speech_prob`.
- **Status:** Fixed. A clip needs 2 windows of 50 ms above RMS 180. Groq is asked for `verbose_json` at temperature 0, and clips whose segments all have `no_speech_prob` above 0.6 are dropped. Verified on the CoreS3: speech from a nearby Mac speaker filled 10–19 windows (peak RMS 400–550) and was transcribed. Room noise with music filled 1 window and was rejected without contacting Groq. Calibration notes are in `docs/voice-search.md`.

### 7. A failed save of a rotated refresh token goes unnoticed
- **Where:** `MediaDeck/Spotify.cpp`, `Spotify::token()`
- **Problem:** Spotify can replace the refresh token on each refresh. If saving it fails, the device works until the next reboot and then loses its Spotify link.
- **Fix:** Remember an unsaved token and retry the save until it succeeds.
- **Status:** Fixed. An unsaved token is retried every 60 s until it is stored.

## Efficiency

### 8. Spotify request volume and size
- **Where:** `MediaDeck/Lan.cpp` (`httpsText`), `MediaDeck/Spotify.cpp`
- **Problem:** Every request opens a new TLS connection (`setReuse(false)`, new client per call): `/me/player` every 3 s, devices every 12 s, and the saved-track check every 20 s. Responses include large `available_markets` lists. Paused playback is polled as often as active playback.
- **Fix:** Keep one Spotify HTTPS connection alive and close it when idle. Add `market=from_token` to `/me/player`, `/me/tracks` and `/search`. Poll paused playback less often, and poll soon after the current track should end.
- **Status:** Fixed. The Spotify task keeps one TLS connection, retries once on a dropped keep-alive (not after a POST read timeout), and releases it after 15 s idle or right away while the screen sleeps. `market=from_token` stays on `/me/player` only (see item 18). Paused playback polls every 6 s, and playback polls about 1 s after the track should end. Verified on the CoreS3: HTTP 200 on every poll. Reuse of the connection was not measured directly.

### 9. UPnP polling slows down controls
- **Where:** `MediaDeck/Upnp.cpp`, `MediaDeck/Network.cpp`
- **Problem:** Each poll of a playing renderer makes up to 5 SOAP calls in a row, each with a new TCP connection and a 650 ms timeout, every 1.1 s. Taps share the same task, so a slow renderer can delay a tap by about 3 s.
- **Fix:** Refresh the transport actions, volume and mute only every few seconds, after a state change, or after a command.
- **Status:** Fixed. Actions, volume and mute refresh every 5 s, on a state change, or after a command. Other polls make 1 or 2 SOAP calls.

### 10. The artwork cache is too small for search
- **Where:** `MediaDeck/LocalArt.cpp`
- **Problem:** Six slots are shared by search thumbnails, the backdrop and Spotify artwork. Scrolling the results evicts images still in use and downloads them again.
- **Fix:** Raise the cache to 12 slots. Thumbnails are small, and the 256 KB per-image cap still applies in PSRAM.
- **Status:** Fixed. 12 slots.

### 11. Nothing slows down in standby
- **Where:** `MediaDeck/Network.cpp`, `MediaDeck/Display.cpp`
- **Problem:** While the screen sleeps, UPnP polling and artwork downloads continue at full rate.
- **Fix:** Tell the network task when the display sleeps. Skip artwork requests and poll UPnP less often while asleep. Discovery keeps running, as AGENTS.md requires.
- **Status:** Fixed. The display tells the network task when it sleeps. Artwork is skipped, UPnP polls every 5 s, the Spotify connection is released, and the CPU runs at 80 MHz. Verified on the CoreS3 with a temporary forced-sleep hook: 24 UPnP polls per 30 s awake versus 6 asleep, 50 artwork lookups versus 0, 41 KB more free RAM, and everything resumed on wake.

### 12. Minor efficiency items
- **12a.** The Spotify Playing view decodes the 300 px album JPEG on every redraw (`Display.cpp`, `spotifyArt`). **Fix:** Cache the decoded 86 px thumbnail in a sprite. **Status:** Fixed. A PSRAM sprite caches the 86 px cover.
- **12b.** Voice capture queues one 50 ms chunk at a time, although M5Unified supports two queued buffers (`Voice.cpp`). **Fix:** Keep two chunks queued. **Status:** Fixed. Two chunks stay queued, with timeouts if the mic task stops. Verified with spoken clips, both the second-tap send and the automatic send at 10 seconds.
- **12c.** `Retry-After` is ignored for Groq 429 and Spotify 503 responses. **Fix:** Honor it with a cooldown. **Status:** Fixed. Groq 429 blocks the mic until `Retry-After` ends (30 s by default). Spotify 5xx responses with `Retry-After` get a group cooldown. Checked in code only, because a real 429 or 503 can't be triggered safely.

## Imperfections

### 13. The screen can stay on indefinitely
- **Where:** `MediaDeck/Display.cpp`, `render()`
- **Problem:** Idle standby requires Wi-Fi and a known output. If Wi-Fi is down, or Spotify isn't linked and no receiver is found, the screen never sleeps.
- **Fix:** Apply the 60-minute idle timer whenever nothing is playing and nothing is pending, online or not. No-output standby still requires confirmation.
- **Status:** Fixed. Idle standby no longer needs Wi-Fi or an output. README and AGENTS.md updated. Verified on the CoreS3 with a temporary 20 s timeout: the screen stayed on during playback, slept with Wi-Fi off, woke on a tap, and Wi-Fi reconnected afterwards.

### 14. Only the first 12 receivers are tracked
- **Where:** `MediaDeck/Network.cpp`, `registerSightings()`
- **Problem:** Receivers beyond 12 stay hidden for as long as the first 12 remain on the network.
- **Fix:** When the list is full, replace the oldest idle receiver.
- **Status:** Won't fix. Replacing a receiver that is still on the network would make two sets of receivers evict each other on every discovery pass, closing Cast connections each time. 12 receivers is enough for a home network.

### 15. Credentials are stored unencrypted
- **Where:** Device preferences (NVS)
- **Problem:** The Wi-Fi password, Spotify refresh token and Groq key can be read by anyone with physical access to the flash.
- **Fix:** Flash and NVS encryption, which this Arduino build setup doesn't support without a custom bootloader configuration.
- **Status:** Won't fix. NVS encryption needs flash encryption and a custom partition and bootloader setup that the Arduino CLI build doesn't provide. Physical access to the device remains the trust boundary.

### 16. Compiler warnings
- **Where:** `MediaDeck/Spotify.cpp`
- **Problem:** A build with all warnings shows 5 missing-field-initializer warnings.
- **Fix:** Initialize the fields explicitly.
- **Status:** Fixed. A build with all warnings shows none in Media Deck code.

## Found while fixing

### 17. Keep-alive transport lost its CA bundle
- **Where:** `MediaDeck/Lan.cpp`, `httpsText`
- **Problem:** `NetworkClientSecure::stop()` clears the whole TLS context, including the CA bundle hook. The first version of the keep-alive transport attached the bundle once, so every connection after a `stop()` failed with HTTPClient error -1. The CoreS3 showed `http: -1` and the token cooldown growing.
- **Fix:** Attach the CA bundle before every new connection. HTTPClient's negative error codes now reach `STATE` instead of 0.
- **Status:** Fixed. Verified on the CoreS3: HTTP 200 on every poll.

### 18. Search rejected `market=from_token`
- **Where:** `MediaDeck/Spotify.cpp`, `search()` and `library()`
- **Problem:** Found while testing item 8. Without the `user-read-private` scope, `/search` returned 403 "Insufficient client scope".
- **Fix:** Removed the parameter from `/search` and from `/me/tracks`, which couldn't be verified while rate-limited. Recorded in AGENTS.md.
- **Status:** Fixed. Verified on the CoreS3: voice search returned HTTP 200 with 15 mixed results.

### 19. The saved-track check exhausted the Library rate limit
- **Where:** `MediaDeck/Spotify.cpp`, `nowPlaying()`
- **Problem:** `/me/library/contains` ran every 20 s during playback, about 180 requests an hour. The Liked page hit a Spotify cooldown of 81 minutes.
- **Fix:** Check on track changes and at most every 2 minutes.
- **Status:** Fixed. The cooldown from before the fix was still running, so the Liked page itself wasn't rechecked.

### 20. Groq upload occasionally failed to connect
- **Where:** `MediaDeck/Voice.cpp`, `MediaDeck/Spotify.cpp`
- **Problem:** One of four spoken clips failed with "Voice service unreachable" while the Spotify connection and thumbnail downloads were holding internal RAM.
- **Fix:** The Spotify connection is released on the Search page, and Groq is retried once when the connection fails before the clip is sent.
- **Status:** Fixed. Three later clips succeeded. Free internal RAM on the Search page is now about 85–140 KB.

## Verification

- Both build targets pass, with no warnings in Media Deck code.
- Device tests ran on the diagnostics build, partly with temporary hooks that were removed afterwards. The normal build is installed again.
- Checked on the CoreS3:
  - Spotify keep-alive polling (HTTP 200)
  - Token cooldown
  - Podcast episodes
  - Cast command replies
  - Voice gate, transcription and search
  - Second-tap and automatic send
  - Standby: polling, artwork, CPU and RAM
  - Idle sleep without Wi-Fi, and wake on tap
- Checked in code only, because these failure paths can't be triggered safely on the live account or devices:
  - Revoked refresh token (item 1)
  - UPnP re-describe after failures (item 3)
  - Failed token save (item 7)
  - Groq and Spotify `Retry-After` (item 12c)
