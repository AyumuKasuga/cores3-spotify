#include "Ui.h"

#include <algorithm>
#include <cmath>

#include "LocalArt.h"

namespace ui {
namespace {
void searchKeyboard() {
  constexpr const char* letters[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
  constexpr const char* numbers[] = {"1234567890", "-&.'!?_", "@+/():"};
  for (int row = 0; row < 3; ++row) {
    const char* keys = searchNumbers ? numbers[row] : letters[row];
    const int count = strlen(keys);
    for (int i = 0; i < count; ++i) {
      const int x = (W - count * 31) / 2 + i * 31;
      const int y = 61 + row * 42;
      canvas.fillSmoothRoundRect(x, y, 29, 38, 6, Button);
      center(String(keys[i]), x + 14, y + 9, label(), White);
      localHit(x, y, 31, 41, Local::SearchKey, keys[i]);
    }
  }
  canvas.fillSmoothRoundRect(7, 190, 53, 43, 7, Button);
  center(searchNumbers ? "ABC" : "123", 33, 203, &fonts::DejaVu12, White);
  localHit(5, 189, 57, 48, Local::SearchKey, -1);
  canvas.fillSmoothRoundRect(64, 190, 111, 43, 7, Button);
  center("Space", 119, 203, &fonts::DejaVu12, White);
  localHit(63, 189, 113, 48, Local::SearchKey, ' ');
  canvas.fillSmoothRoundRect(179, 190, 60, 43, 7, Button);
  center("Delete", 208, 203, &fonts::DejaVu12, White);
  localHit(178, 189, 62, 48, Local::SearchKey, -2);
  canvas.fillSmoothRoundRect(243, 190, 70, 43, 7, Ice);
  center("Search", 278, 203, &fonts::DejaVu12, Base);
  localHit(241, 189, 76, 48, Local::SearchSubmit);
}

int searchMaxScroll() {
  if (!spotify || spotify->page != SpotifyPage::Search) return 0;
  const int height = int(spotify->items.size()) * SearchRow + (spotify->more ? SearchRow : 0);
  return std::max(0, height - (H - SearchTop));
}

const char* voiceNote(VoiceStatus status) {
  switch (status) {
    case VoiceStatus::Setup: return "Set up voice over USB";
    case VoiceStatus::NoSpeech: return "No speech heard. Try again.";
    case VoiceStatus::Sending: return "Transcribing...";
    case VoiceStatus::Offline: return "Voice service unreachable";
    case VoiceStatus::Rejected: return "Check the Groq API key";
    case VoiceStatus::Limited: return "Voice limit reached. Try later.";
    case VoiceStatus::Error: return "Voice input failed. Try again.";
    default: return "";
  }
}
}  // namespace

bool searchShowing() {
  return showingSpotify && spotifyTab == SpotifyPage::Search;
}

bool voiceBusy() {
  const auto status = voiceStatus();
  return status == VoiceStatus::Recording || status == VoiceStatus::Sending;
}

void submitSearch(String query) {
  query.trim();
  if (!spotifySearch(query)) return;
  searchText = std::move(query);
  searchScroll = 0;
  searchEditing = false;
  searchBusy = true;
  spotify.reset();
}

void searchMore() {
  if (spotify && spotify->retryAt && int32_t(spotify->retryAt - millis()) > 0) return;
  if (!searchBusy && spotify && spotify->page == SpotifyPage::Search && spotify->more && spotifyMoreSearch()) {
    searchBusy = true;
  }
}

void scrollSearch(int origin, int distance) {
  searchScroll = std::clamp(origin + distance, 0, searchMaxScroll());
  if (distance > 0 && searchScroll >= searchMaxScroll() - SearchRow) searchMore();
}

void searchView() {
  canvas.fillSmoothRoundRect(7, 5, 41, 44, 9, Button);
  stroke(29, 20, 23, 27, Ice, 1.3f);
  stroke(23, 27, 29, 34, Ice, 1.3f);
  localHit(0, 0, 49, 52, Local::SearchOpen);
  canvas.fillSmoothRoundRect(53, 5, 206, 44, 9, Panel);
  const String& query = searchEditing ? searchDraft : searchText;
  text(query.isEmpty() ? "Search Spotify" : query, 62, 17, 187, label(), query.isEmpty() ? Muted : White);
  if (!voiceBusy()) localHit(51, 0, 210, 52, Local::SearchEdit);
  const auto voice = voiceStatus();
  const bool recording = voice == VoiceStatus::Recording;
  canvas.fillSmoothRoundRect(265, 5, 48, 44, 9, recording ? Gold : Button);
  if (recording) {
    stroke(289, 36, 289, 19, Base, 1.8f);
    stroke(289, 18, 281, 26, Base, 1.8f);
    stroke(289, 18, 297, 26, Base, 1.8f);
  } else {
    microphone(289, 27, voice == VoiceStatus::Sending ? Dim : Ice);
  }
  if (voice != VoiceStatus::Sending) localHit(263, 0, 57, 52, Local::SearchMic);

  if (searchEditing) {
    searchKeyboard();
    return;
  }
  if (recording) {
    const uint32_t elapsed = millis() - voiceStarted();
    const uint32_t remaining = elapsed < VoiceDurationMs ? VoiceDurationMs - elapsed : 0;
    center("Listening", 160, 89, headline(), White);
    center("Tap to send  " + String((remaining + 999) / 1000) + "s", 160, 135, label(), Gold);
    return;
  }
  if (voiceBusy()) {
    center(voiceNote(voice), 160, 106, label(), White);
    return;
  }
  const SpotifyFrame* view = spotify && spotify->page == SpotifyPage::Search &&
                             spotify->searchQuery == searchText ? spotify.get() : nullptr;
  const int32_t retry = view && view->retryAt ? int32_t(view->retryAt - millis()) : 0;
  if (!view || view->items.empty()) {
    const char* heading = searchVoice ? voiceNote(voice) : "";
    if (searchBusy) heading = "Searching...";
    else if (!*heading && view && view->status != SpotifyStatus::Ready) heading = spotifyNote(view->status);
    else if (!*heading) heading = searchText.isEmpty() ? "Tap the mic or search field" : "No results";
    if (!searchBusy && view && view->retryAt) {
      heading = retry > 0 ? spotifyNote(view->status) : "Spotify search ready to retry";
      if (retry > 0) center("Retry in " + timeText((retry + 999) / 1000), 160, 140, &fonts::DejaVu12, Muted);
      else {
        canvas.fillSmoothRoundRect(103, 134, 114, 44, 9, Button);
        center("Retry search", 160, 148, &fonts::DejaVu12, Ice);
        localHit(100, 131, 120, 50, Local::SearchSubmit, 1);
      }
    }
    center(heading, 160, 105, label(), White);
    return;
  }

  searchScroll = std::clamp(searchScroll, 0, searchMaxScroll());
  canvas.setClipRect(0, SearchTop, W, H - SearchTop);
  for (int i = searchScroll / SearchRow; i < int(view->items.size()); ++i) {
    const int y = SearchTop + i * SearchRow - searchScroll;
    if (y >= H) break;
    const auto& item = view->items[i];
    canvas.fillSmoothRoundRect(9, y + 2, 302, 40, 8, Panel);
    if (auto art = artworkFor(item.artUrl)) {
      const float scale = 34.0f / std::max(art->width, art->height);
      if (art->png) canvas.drawPng(art->bytes, art->size, 13, y + 5, 0, 0, 0, 0, scale, scale);
      else canvas.drawJpg(art->bytes, art->size, 13, y + 5, 0, 0, 0, 0, scale, scale);
    } else {
      icon(Icon::Note, 30, y + 22, Dim);
    }
    text(item.name, 55, y + 4, 240, label(), White);
    String detail = item.type == "track" ? "Song" : item.type == "album" ? "Album" :
                    item.type == "artist" ? "Artist" : "Playlist";
    if (!item.subtitle.isEmpty()) detail += " / " + item.subtitle;
    text(detail, 55, y + 24, 240, &fonts::DejaVu9, Muted);
    const int top = std::max(SearchTop, y + 2);
    localHit(9, top, 302, std::min(H, y + 42) - top, Local::SpotifyItem, i);
  }
  const int footer = SearchTop + int(view->items.size()) * SearchRow - searchScroll;
  if (view->more && footer < H) {
    center(retry > 0 ? spotifyNote(view->status) : searchBusy ? "Loading more..." : "More results",
           160, footer + 12, &fonts::DejaVu12, Ice);
    localHit(9, footer, 302, SearchRow, Local::SearchMore);
  }
  canvas.clearClipRect();
  if (view->status == SpotifyStatus::ChooseDevice) {
    canvas.fillSmoothRoundRect(42, 205, 236, 33, 8, Button);
    center("Choose a playback device", 160, 213, &fonts::DejaVu12, Gold);
    hits.insert(hits.begin(), {42, 201, 236, 39, nullptr, Play, int(SpotifyPage::Devices), Local::SpotifyTab});
  } else if (searchVoice && *voiceNote(voice)) {
    canvas.fillSmoothRoundRect(42, 209, 236, 27, 8, Button);
    center(voiceNote(voice), 160, 215, &fonts::DejaVu12, Gold);
  }
}

void searchAction(Local action, int index) {
  if (action == Local::SearchOpen) {
    if (searchShowing() && searchEditing) {
      searchEditing = false;
    } else if (searchShowing()) {
      voiceCancel();
      searchVoice = searchBusy = false;
      spotifyTab = SpotifyPage::NowPlaying;
      spotify.reset();
      if (searchFromHome) {
        showingSpotify = false;
        spotifyClose();
      } else {
        spotifyOpen(spotifyTab);
      }
    } else if (spotifyOpen(SpotifyPage::Search)) {
      searchFromHome = !showingSpotify;
      showingSpotify = true;
      spotifyTab = SpotifyPage::Search;
      searchText = "";
      searchScroll = 0;
      searchVoice = searchBusy = searchEditing = false;
      spotify.reset();
    }
  } else if (action == Local::SearchEdit) {
    if (!searchEditing) searchDraft = searchText;
    searchVoice = false;
    searchEditing = true;
  } else if (action == Local::SearchMic) {
    if (voiceStatus() == VoiceStatus::Recording) voiceSend();
    else {
      searchEditing = false;
      // Keep the note visible when Groq asked to wait before the next clip.
      searchVoice = voiceRecord() || voiceStatus() == VoiceStatus::Limited;
    }
  } else if (action == Local::SearchKey) {
    if (index == -1) searchNumbers = !searchNumbers;
    else if (index == -2) clipLast(searchDraft);
    else if (searchDraft.length() < 160) searchDraft += char(index);
  } else if (action == Local::SearchSubmit) {
    searchVoice = false;
    submitSearch(index ? searchText : searchDraft);
  } else if (action == Local::SearchMore) {
    searchMore();
  }
}

}  // namespace ui
