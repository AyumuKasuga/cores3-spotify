#include "Ui.h"
#include "Chimes.h"
#include "LocalArt.h"
#include "Pictures.h"

#include <algorithm>

namespace ui {
namespace {
int searchMaxScroll() {
  if (!spotify || spotify->page != SpotifyPage::Search) return 0;
  const int height = int(spotify->items.size()) * SearchRow + (spotify->more ? SearchRow : 0);
  return std::max(0, height - (H - SearchTop));
}

const char* voiceNote(VoiceStatus status) {
  switch (status) {
    case VoiceStatus::Setup: return "Set up voice on a computer";
    case VoiceStatus::NoSpeech: return "No speech heard";
    case VoiceStatus::Sending: return "Transcribing";
    case VoiceStatus::Offline: return "Voice service unreachable";
    case VoiceStatus::Rejected: return "Check the Groq API key";
    case VoiceStatus::Limited: return "Voice limit reached";
    case VoiceStatus::Error: return "Voice input failed";
    default: return "";
  }
}
}  // namespace

bool searchShowing() { return showingSpotify && spotifyTab == SpotifyPage::Search; }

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
  if (!searchBusy && spotify && !spotify->retry.left(millis()) && spotify->page == SpotifyPage::Search &&
      spotify->more && spotifyMoreSearch()) {
    searchBusy = true;
  }
}

void scrollSearch(int origin, int distance) {
  searchScroll = std::clamp(origin + distance, 0, searchMaxScroll());
  if (distance > 0 && searchScroll >= searchMaxScroll() - SearchRow) searchMore();
}

void itemRow(const SpotifyItem& item, int index, int y, int height, int top) {
  const int middleY = y + height / 2;
  card(Margin, y, ContentWidth, height);
  if (const auto cover = pictureFor(artworkFor(item.artUrl), PictureKind::Row)) {
    cover->draw(Margin + 2, middleY - 17, 8);
  } else {
    icon(Icon::Note, Margin + 19, middleY, Line);
  }
  const char* kind = item.type == "track"    ? "Song" :
                     item.type == "album"    ? "Album" :
                     item.type == "artist"   ? "Artist" :
                     item.type == "playlist" ? "Playlist" :
                                               "";
  String detail = kind;
  if (*kind && !item.subtitle.isEmpty()) detail += " · ";
  detail += item.subtitle;
  constexpr int left = Margin + 46, width = ContentWidth - 46 - 12;
  if (detail.isEmpty()) {
    text(item.name, left, middle(Body, middleY), width, Body, White);
  } else {
    text(item.name, left, middleY - 1, width, Body, White);
    text(detail, left, middleY + 14, width, Caption, Muted);
  }
  const int from = std::max(top, y);
  localHit(Margin, from, ContentWidth, std::min(H, y + height + 3) - from, Local::SpotifyItem, index,
           {Margin, y, ContentWidth, height, 10});
}

// The field and microphone stay in place while the page below them changes.
void searchHeader(bool recording, bool sending) {
  constexpr int left = 44, width = 230;
  backButton(Local::SearchBack);
  shape(left, 4, width, 36, 18, Panel);
  if (searchEditing) {
    inputText(searchDraft, "Search Spotify", left + 16, HeaderMiddle, width - 30);
  } else {
    text(searchText.isEmpty() ? "Search Spotify" : searchText, left + 16, middle(Body, HeaderMiddle), width - 30, Body,
         searchText.isEmpty() ? Dim : White);
  }
  if (!recording && !sending) localHit(46, 0, 230, HeaderBottom, Local::SearchEdit, 0, {left, 4, width, 36, 18});
  circle(298, HeaderMiddle, 18, recording ? Gold : Button);
  icon(recording ? Icon::Send : Icon::Microphone, 298, HeaderMiddle, recording ? Base : White, sending ? 88 : 255);
  if (!sending) localHit(276, 0, 44, HeaderBottom, Local::SearchMic, 0, round(298, HeaderMiddle, 18));
}

// The ring around the microphone runs out with the recording time.
void recordingView() {
  const uint32_t elapsed = std::min<uint32_t>(millis() - voiceStarted(), VoiceDurationMs);
  constexpr int y = 116;
  circle(160, y, 44, Panel);
  icon(Icon::MicrophoneLarge, 160, y, Gold);
  ring(160, y, 50, 4, 360.0f * elapsed / VoiceDurationMs, 360, Gold);
  center("Listening", 160, 194, Heading, White);
  center("Tap to send", 160, 216, Caption, Muted);
  localHit(0, HeaderBottom, W, H - HeaderBottom, Local::SearchMic, 0, round(160, y, 44));
}

void searchView() {
  const auto voice = voiceStatus();
  const bool recording = voice == VoiceStatus::Recording, sending = voice == VoiceStatus::Sending;
  searchHeader(recording, sending);
  if (searchEditing) {
    String query = searchDraft;
    query.trim();
    drawKeyboard(searchKeys, "Search", Local::SearchKey, Local::SearchSubmit, !query.isEmpty());
    return;
  }
  if (recording) {
    recordingView();
    return;
  }
  if (sending) {
    center(voiceNote(voice), 160, middle(Body, 124), Body, Muted);
    return;
  }
  const SpotifyFrame* view =
      spotify && spotify->page == SpotifyPage::Search && spotify->searchQuery == searchText ? spotify.get() : nullptr;
  const uint32_t wait = view ? view->retry.left(millis()) : 0;
  if (!view || view->items.empty()) {
    const char* spoken = searchVoice ? voiceNote(voice) : "";
    if (searchBusy) {
      center("Searching", 160, middle(Body, 124), Body, Muted);
    } else if (view && view->retry.started()) {
      if (wait) {
        notice(Icon::Search, spotifyNote(view->status), "Try again in " + waitText(wait));
      } else {
        notice(Icon::Search, "Ready to search again", "");
        button(100, 160, 120, 40, "Try again", Button, White, Local::SearchSubmit, 1, 8);
      }
    } else if (*spoken) {
      const bool again = voice == VoiceStatus::NoSpeech || voice == VoiceStatus::Offline || voice == VoiceStatus::Error;
      notice(Icon::Microphone, spoken, again ? "Tap the microphone to try again" : "");
    } else if (view && view->status != SpotifyStatus::Ready) {
      notice(Icon::Search, spotifyNote(view->status), "");
    } else if (searchText.isEmpty()) {
      notice(Icon::Search, "Find something to play", "Type a name, or tap the microphone");
    } else {
      notice(Icon::Search, "No results", "Check the spelling or try another name");
    }
    return;
  }

  searchScroll = std::clamp(searchScroll, 0, searchMaxScroll());
  clipRows(SearchTop);
  for (int i = searchScroll / SearchRow; i < int(view->items.size()); ++i) {
    const int y = SearchTop + i * SearchRow - searchScroll;
    if (y >= H) break;
    itemRow(view->items[i], i, y, SearchRow - 3, SearchTop);
  }
  const int footer = SearchTop + int(view->items.size()) * SearchRow - searchScroll;
  if (view->more && footer < H) {
    center(wait       ? spotifyNote(view->status) :
           searchBusy ? "Loading more" :
                        "More results",
           160, middle(Caption, footer + SearchRow / 2), Caption, Ice);
    localHit(Margin, footer, ContentWidth, SearchRow, Local::SearchMore, 0,
             {Margin, footer, ContentWidth, SearchRow - 3, 10});
  }
  clipRows();
  if (view->status == SpotifyStatus::ChooseDevice) {
    button(80, 200, 160, 34, "Choose a device", Line, Gold, Local::SpotifyTab, int(SpotifyPage::Devices));
    std::rotate(hits.rbegin(), hits.rbegin() + 1, hits.rend());  // It covers the results.
  }
}

void searchAction(Local action, int index) {
  if (action == Local::SearchBack) {
    const bool leaving = searchFromHome ? spotifyClose() : spotifyOpen(SpotifyPage::NowPlaying);
    if (!leaving) {
      showToast("Spotify is busy. Try again.");
      return;
    }
    voiceCancel();
    searchVoice = searchBusy = searchEditing = false;
    spotifyStarting = false;
    spotifyTab = SpotifyPage::NowPlaying;
    showingSpotify = !searchFromHome;
    spotify.reset();
  } else if (action == Local::SearchOpen) {
    if (spotifyOpen(SpotifyPage::Search)) {
      searchFromHome = !showingSpotify;
      showingSpotify = true;
      spotifyTab = SpotifyPage::Search;
      searchText = "";
      searchScroll = 0;
      searchVoice = searchBusy = false;
      // Start with the keyboard open, since a new search always begins with a query.
      searchDraft = "";
      searchKeys = {};
      searchEditing = true;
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
      stopChimes();
      searchVoice = voiceRecord() || voiceStatus() == VoiceStatus::Limited;
    }
  } else if (action == Local::SearchKey) {
    pressKey(searchKeys, searchDraft, index, MaxSearchQuery);
  } else if (action == Local::SearchSubmit) {
    searchVoice = false;
    submitSearch(index ? searchText : searchDraft);
  } else if (action == Local::SearchMore) {
    searchMore();
  }
}

}  // namespace ui
