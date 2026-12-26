#include "check.h"
#include "Markup.h"

TEST(xml_value_finds_namespaced_fields) {
  const String xml = "<root><upnp:class>object.item</upnp:class><dc:title>Song</dc:title><empty/></root>";
  CHECK_TEXT(xmlValue(xml, "title"), "Song");
  CHECK_TEXT(xmlValue(xml, "class"), "object.item");
  int end = 0;
  CHECK_TEXT(xmlValue(xml, "empty", 0, &end), "");
  CHECK(end > 0);
  CHECK_TEXT(xmlValue(xml, "missing", 0, &end), "");
  CHECK(end == -1);
}

TEST(xml_value_continues_from_an_offset) {
  const String xml = "<a><item>one</item><item>two</item></a>";
  int end = 0;
  CHECK_TEXT(xmlValue(xml, "item", 0, &end), "one");
  CHECK_TEXT(xmlValue(xml, "item", end), "two");
}

TEST(xml_value_ignores_unclosed_elements) {
  CHECK_TEXT(xmlValue("<title>Song", "title"), "");
  CHECK_TEXT(xmlValue("<title", "title"), "");
}

TEST(xml_decode_handles_entities_and_cdata) {
  CHECK_TEXT(xmlDecode("Tom &amp; Jerry &lt;3&gt; &quot;hi&quot; &apos;x&apos;"), "Tom & Jerry <3> \"hi\" 'x'");
  CHECK_TEXT(xmlDecode("caf&#233; &#x1F600;"), "caf\xC3\xA9 \xF0\x9F\x98\x80");
  CHECK_TEXT(xmlDecode("<![CDATA[<b>raw</b>]]>"), "<b>raw</b>");
  CHECK_TEXT(xmlDecode("AT&T &bogus; &#xD800;"), "AT&T &bogus; ");
}

TEST(urls_resolve_against_their_base) {
  CHECK_TEXT(httpOrigin("http://10.0.0.5:49152/desc.xml"), "http://10.0.0.5:49152");
  CHECK_TEXT(httpOrigin("http://host"), "http://host");
  CHECK_TEXT(httpOrigin("not a url"), "");
  const String base = "http://10.0.0.5:49152/upnp/desc.xml";
  CHECK_TEXT(resolveUrl(base, "/control"), "http://10.0.0.5:49152/control");
  CHECK_TEXT(resolveUrl(base, "control"), "http://10.0.0.5:49152/upnp/control");
  CHECK_TEXT(resolveUrl(base, "https://cdn.example/a.jpg"), "https://cdn.example/a.jpg");
  CHECK_TEXT(resolveUrl(base, "//cdn.example/a.jpg"), "http://cdn.example/a.jpg");
  CHECK_TEXT(resolveUrl("http://10.0.0.5", "art.jpg"), "http://10.0.0.5/art.jpg");
}

TEST(time_seconds_parses_upnp_durations) {
  CHECK(timeSeconds("0:03:25") == 205);
  CHECK(timeSeconds("01:00:00.500") == 3600);
  CHECK(timeSeconds("NOT_IMPLEMENTED") == -1);
  CHECK(timeSeconds("0:61:00") == -1);
  CHECK(timeSeconds("0:01:00x") == -1);
}

TEST(receiver_states_source_and_actions) {
  CHECK(upnpState("PLAYING") == PlayerState::Playing);
  CHECK(upnpState("PAUSED_PLAYBACK") == PlayerState::Paused);
  CHECK(upnpState("TRANSITIONING") == PlayerState::Buffering);
  CHECK(upnpState("STOPPED") == PlayerState::Idle);
  CHECK(upnpState("NO_MEDIA_PRESENT") == PlayerState::Idle);
  CHECK(castState("PLAYING") == PlayerState::Playing);
  CHECK(castState("PAUSED") == PlayerState::Paused);
  CHECK(castState("BUFFERING") == PlayerState::Buffering);
  CHECK(castState("IDLE") == PlayerState::Idle);
  CHECK(castState("") == PlayerState::Idle);
  CHECK_TEXT(upnpSource("Spotify:track:abc"), "Spotify Connect");
  CHECK_TEXT(upnpSource("http://10.0.0.2/stream.mp3"), "UPnP / DLNA");
  CHECK(hasAction("Play, Pause,Seek", "pause"));
  CHECK(hasAction("Play", "Play"));
  CHECK(!hasAction("Play,PauseAll", "Pause"));
  CHECK(!hasAction("", "Play"));
}

TEST(codepoints_decode_and_skip_invalid_bytes) {
  const String text = "aЖ夜🌴\xff";
  unsigned at = 0;
  CHECK(nextCodepoint(text, at) == 'a');
  CHECK(nextCodepoint(text, at) == 0x416);
  CHECK(nextCodepoint(text, at) == 0x591C);
  CHECK(nextCodepoint(text, at) == 0x1F334);
  CHECK(nextCodepoint(text, at) == 0xFFFD);
  CHECK(at == text.length());
  at = 0;
  CHECK(nextCodepoint("\xe5\xa4", at) == 0xFFFD);
  CHECK(at == 1);
}

TEST(display_text_keeps_scripts_and_drops_emoji) {
  CHECK_TEXT(displayText("Plain (ASCII)"), "Plain (ASCII)");
  CHECK_TEXT(displayText("Группа крови"), "Группа крови");
  CHECK_TEXT(displayText("夜に駆ける"), "夜に駆ける");
  CHECK_TEXT(displayText("Chill 🌴"), "Chill");
  CHECK_TEXT(displayText("Love ❤️ Song"), "Love ❤ Song");
  CHECK_TEXT(displayText("a\u00a0b\u200bc"), "a bc");
}

TEST(display_text_joins_voiced_kana) {
  CHECK_TEXT(displayText("か\u3099き\u3099ち\u3099つ\u3099て\u3099と\u3099"), "がぎぢづでど");
  CHECK_TEXT(displayText("は\u3099は\u309Aホ\u3099ホ\u309Aウ\u3099"), "ばぱボポヴ");
  CHECK_TEXT(displayText("な\u3099"), "な");
}

TEST(display_text_joins_cyrillic_marks_and_never_ends_up_blank) {
  CHECK_TEXT(displayText("Чаи\u0306ка, е\u0308лка, Украі\u0308на"), "Чайка, ёлка, Україна");
  CHECK_TEXT(displayText("Cafe\u0301"), "Cafe");
  CHECK_TEXT(displayText("🔥🔥"), "□");
}

TEST(lines_break_at_spaces_or_between_asian_characters) {
  CHECK(lineBreak("one two", 7) == 7);
  CHECK(lineBreak("one two", 5) == 3);
  CHECK(lineBreak("one two", 3) == 3);
  CHECK(lineBreak("single", 4) == 4);
  CHECK(lineBreak("Группа крови", 17) == 12);
  CHECK(lineBreak("夜に駆ける", 9) == 9);
  CHECK(lineBreak("夜 に駆ける", 10) == 10);
  CHECK(lineBreak("スター", 6) == 3);
  CHECK(lineBreak("봄날 노래", 10) == 6);
}
