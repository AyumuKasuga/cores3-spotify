# Voice and catalog search

Research checked December 7, 2026. The firmware implements the mixed search view and the Groq recording flow. Hardware checks covered typed input, all four result types, scrolling, and pagination with fixture results. Spotify responded to live catalog search with a rate limit of roughly two and a half hours. Live catalog playback and transcription still need a device check once Spotify's cooldown expires and a Groq key is configured.

## Speech provider

Start with Groq's `whisper-large-v3-turbo` on its Free plan. It supports multilingual transcription and short WAV uploads over HTTPS. Both Turbo and `whisper-large-v3` currently list 20 requests per minute, 2,000 per day, 7,200 audio seconds per hour, and 28,800 audio seconds per day. Use the full model as a comparison if Turbo struggles with artist and track names. The published minimum billable duration is 10 seconds on paid usage. Check the account's limits before deploying. [Transcription API](https://console.groq.com/docs/speech-to-text) · [Free plan limits](https://console.groq.com/docs/rate-limits) · [Billing FAQ](https://console.groq.com/docs/billing-faqs)

| Provider | Free access | Fit for Media Deck |
| --- | --- | --- |
| Groq Whisper | Recurring Free plan quota | First choice. A direct multipart WAV request can return plain text or JSON. [Groq transcription](https://console.groq.com/docs/speech-to-text) |
| Cloudflare Workers AI Whisper Turbo | 10,000 Neurons per day on Workers Free | Recurring-free fallback. The REST model accepts Base64 audio, which increases the upload size. [Pricing](https://developers.cloudflare.com/workers-ai/platform/pricing/) · [Model](https://developers.cloudflare.com/workers-ai/models/whisper-large-v3-turbo/) |
| Deepgram | $200 in starter credit, then usage-based pricing | Useful for a transcription comparison. [Pricing](https://deepgram.com/pricing) |

The CoreS3 has dual microphones and can capture the audio locally. Espressif MultiNet can recognize a configured set of commands offline. Free-form song and artist names are a better fit for hosted transcription on this hardware. [CoreS3 hardware](https://docs.m5stack.com/en/core/CoreS3) · [Espressif MultiNet](https://docs.espressif.com/projects/esp-sr/en/latest/esp32s3/speech_command_recognition/README.html)

## Firmware flow

1. Tap the mic once to start recording. Replace the mic with an up arrow and show **Tap to send** with a countdown. Keep recording after the user lifts their finger. A second tap stops and sends the clip immediately. If there is no second tap, stop and send automatically at 10 seconds. Route the second tap and the timer through one stop-and-send action so the clip uploads once. Keep 16 kHz, 16-bit mono PCM in PSRAM. Ten seconds uses 320,000 bytes plus the WAV header.
2. Upload only the captured clip directly to the transcription service over TLS. Provision a separate provider key via USB and keep it in device preferences. Keep the key and audio out of logs and Git. Free the recording buffer after the request. Groq offers an account-level Zero Data Retention setting for transcription. [Groq data controls](https://console.groq.com/docs/your-data)
3. Keep recording and upload off the display and playback workers. Return the transcript as an editable query. Offer retry and typed search when there is no speech, an uncertain result, a network error, or a quota limit. Ask Spotify only after a submitted query, and start playback only when the user chooses a result.

## Search on the 320 × 240 display

- Add a Search entry point to Spotify. Keep the query and 44 px microphone target visible while the user scrolls. Show status for recording, transcription, searching, and no results.
- Use one scrollable list that mixes songs, albums, artists, and playlists in relevance order. Show each row's thumbnail, title, and type, with artist or playlist owner when useful. Open the most relevant matches at the top.
- Fetch Spotify `GET /v1/search` with `track,artist,album,playlist` and start with `limit=4` per type. Merge the returned lists on the CoreS3. Rank exact names and title-plus-artist matches first, then use query word matches and Spotify's order within each type. Near the end of the list, fetch the next offset, deduplicate by URI, and append the new ranked results while keeping the visible rows in place. The API caps each type at 10 results per request. [Spotify Search](https://developer.spotify.com/documentation/web-api/reference/search)
- Reuse Media Deck's existing Spotify session and output selection. Play a selected song URI directly, or use an album, artist, or playlist URI as the playback context. Artist details can show releases from the artist albums endpoint. Development Mode has no artist top-tracks endpoint and exposes playlist items only for playlists the user owns or collaborates on. Other playlists can still be shown from search and offered as a playable context where Spotify permits it. [Playback API](https://developer.spotify.com/documentation/web-api/reference/start-a-users-playback) · [Artist albums](https://developer.spotify.com/documentation/web-api/reference/get-an-artists-albums) · [Development Mode restrictions](https://developer.spotify.com/documentation/web-api/tutorials/february-2026-migration-guide)

## Speech gate calibration

Checked on the CoreS3 on December 7, 2026. A clip counts as speech when at least 2 windows of 50 ms exceed RMS 180. Speech played from a MacBook speaker nearby filled 10–19 windows with a peak RMS of 400–550. A clip of room noise with music from the JBL filled 1 window, from the tap itself, and was rejected without contacting Groq. Groq's `verbose_json` result then drops clips whose segments all report `no_speech_prob` above 0.6. Diagnostics builds report `voice_windows` and `voice_peak_rms` in `STATE` for further tuning.

## Hardware checks

1. Verify mixed ranking, scroll-to-load, and playback routing on the CoreS3.
2. With a Groq key configured, verify second-tap send, automatic send at 10 seconds, and a single upload when the tap and timeout coincide. Compare Turbo with full Whisper on real CoreS3 clips. Measure time from send to results and how often the intended item appears in the first four results. Include short titles, unusual names, relevant languages, silence, and background audio from the JBL.
