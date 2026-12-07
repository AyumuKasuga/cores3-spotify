#include "Upnp.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr char Transport[] = "urn:schemas-upnp-org:service:AVTransport:";
constexpr char Rendering[] = "urn:schemas-upnp-org:service:RenderingControl:";
const char* normalized(const String& state) {
  if (state == "PLAYING") return "playing";
  if (state == "PAUSED_PLAYBACK") return "paused";
  if (state == "TRANSITIONING") return "buffering";
  return "idle";
}

String soapTime(int seconds) {
  char result[24];
  snprintf(result, sizeof(result), "%02d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
  return result;
}

String sourceName(String uri) {
  uri.toLowerCase();
  if (uri.startsWith("spotify")) return "Spotify Connect";
  if (uri.startsWith("airplay")) return "AirPlay";
  if (uri.startsWith("bluetooth")) return "Bluetooth";
  if (uri.startsWith("chromecast")) return "Google Cast";
  return "UPnP / DLNA";
}

bool hasAction(const String& list, const char* action) {
  int from = 0;
  while (from < int(list.length())) {
    int end = list.indexOf(',', from);
    if (end < 0) end = list.length();
    String value = list.substring(from, end);
    value.trim();
    if (value.equalsIgnoreCase(action)) return true;
    from = end + 1;
  }
  return false;
}
}

void Upnp::discover(const Service& service) {
  if (!localUrl(service.location, service.address)) return;
  if (location != service.location) {
    address = service.address;
    location = service.location;
    described = ignored = false;
  }
}

bool Upnp::describe() {
  String xml;
  if (!httpText(location, "", "", xml, 24576)) return false;
  const String name = xmlDecode(xmlValue(xml, "friendlyName"));
  String identity = name + " " + xmlDecode(xmlValue(xml, "modelName"));
  identity.toLowerCase();
  media.player.name = name.isEmpty() ? address.toString() : name;
  extended = identity.indexOf("authentics") >= 0;
  transportUrl = renderUrl = "";
  int end = 0;
  while (end >= 0) {
    const String service = xmlValue(xml, "service", end, &end);
    const String type = xmlDecode(xmlValue(service, "serviceType"));
    const String url = resolveUrl(location, xmlDecode(xmlValue(service, "controlURL")));
    if (!localUrl(url, address)) continue;
    if (type.startsWith(Transport)) {
      transportUrl = url;
      transportType = type;
    } else if (type.startsWith(Rendering)) {
      renderUrl = url;
      renderType = type;
    }
  }
  ignored = transportUrl.isEmpty();
  return !ignored;
}

bool Upnp::soap(const String& url, const String& type, const char* action, String& reply,
                const String& fields, int timeout) {
  if (url.isEmpty()) return false;
  String xml = "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\">"
               "<s:Body><u:";
  xml += action;
  xml += " xmlns:u=\"";
  xml += type;
  xml += "\"><InstanceID>0</InstanceID>";
  xml += fields;
  xml += "</u:";
  xml += action;
  xml += "></s:Body></s:Envelope>";
  return httpText(url, type.isEmpty() ? "" : xml, type + "#" + action, reply, 24576, timeout) &&
         reply.indexOf(String(action) + "Response") >= 0;
}

void Upnp::clock(Player& player, int raw, uint32_t now) {
  if (player.source != "Spotify Connect") {
    player.position = raw;
    return;
  }
  const Player& prior = media.player;
  const bool same = prior.title == player.title && prior.detail == player.detail &&
                    prior.source == player.source && now - observed < 7500;
  if (!same) {
    observedStart = !prior.title.isEmpty() && !player.title.isEmpty() && prior.source == player.source &&
                    prior.state == "playing" && player.state == "playing" && now - observed < 4500;
    origin = now;
    candidate = confirmed = -1;
  } else if (prior.state != player.state) {
    candidate = -1;
    if (prior.state != "playing") origin += now - observed;
    if (prior.state == "playing" && player.state == "paused" && confirmed >= 0) {
      confirmed += (now - confirmedAt) / 1000;
      confirmedAt = now;
    }
  } else if (player.state == "paused") {
    origin += now - observed;
  }
  observed = now;

  const int estimated = (now - origin) / 1000;
  if (raw >= 0 && (player.duration <= 0 || raw < player.duration) &&
      (confirmed >= 0 || !observedStart || raw <= estimated + 5)) {
    if (confirmed >= 0 && raw <= 4 && confirmed - raw > 8) confirmed = -1;
    const float gap = (now - candidateAt) / 1000.0f;
    const int difference = raw - candidate;
    if (candidate >= 0 && gap >= .3f && gap < 6 &&
        ((player.state == "playing" && difference > 0 && fabsf(difference - gap) <= 2.2f) ||
         (player.state == "paused" && difference == 0))) {
      confirmed = raw;
      confirmedAt = now;
    }
    candidate = raw;
    candidateAt = now;
  }
  if (confirmed >= 0 && (player.state == "paused" || now - confirmedAt < 7000)) {
    const int elapsed = confirmed + (player.state == "playing" ? (now - confirmedAt) / 1000 : 0);
    if (player.duration <= 0 || elapsed < player.duration) player.position = elapsed;
  } else if (observedStart && (player.duration <= 0 || estimated < player.duration)) {
    player.position = estimated;
    player.positionEstimated = true;
  }
}

void Upnp::poll() {
  if (!known()) return;
  if (!described) {
    described = describe();
    failures = 0;
    extrasAt = 0;
  }
  if (!described) return;

  String transport, position;
  if (extended && soap(transportUrl, transportType, "GetInfoEx", transport)) {
    position = transport;
  } else if (!soap(transportUrl, transportType, "GetTransportInfo", transport)) {
    if (++failures >= 3) described = false;
    return;
  }
  failures = 0;

  Player next;
  next.name = media.player.name;
  next.kind = "upnp";
  const String state = xmlValue(transport, "CurrentTransportState");
  if (state.isEmpty()) return;
  next.state = normalized(state);
  if (next.state == "idle" && media.player.active() && !idleSamples++) return;
  if (next.state != "idle") idleSamples = 0;
  const uint32_t now = millis();
  const bool refresh = !extrasAt || now - extrasAt >= 5000 || next.state != media.player.state;
  if (refresh) extrasAt = now;

  if (next.active()) {
    if (position.isEmpty()) soap(transportUrl, transportType, "GetPositionInfo", position);
    if (position.isEmpty() && media.available() && media.player.active()) return;
    const String metadata = xmlDecode(xmlValue(position, "TrackMetaData"));
    next.source = sourceName(xmlDecode(xmlValue(position, "TrackURI")));
    next.title = xmlDecode(xmlValue(metadata, "title"));
    next.detail = xmlDecode(xmlValue(metadata, "artist"));
    if (next.detail.isEmpty()) next.detail = xmlDecode(xmlValue(metadata, "creator"));
    next.artKey = resolveUrl(location, xmlDecode(xmlValue(metadata, "albumArtURI")));
    next.duration = timeSeconds(xmlValue(position, "TrackDuration"));
    int elapsed = timeSeconds(xmlValue(position, "RelTime"));
    if (!next.title.isEmpty()) lastMetadata = now;
    else if (lastMetadata && now - lastMetadata < 4200 && next.source == media.player.source) {
      next.title = media.player.title;
      next.detail = media.player.detail;
      next.artKey = media.player.artKey;
      next.duration = media.player.duration;
      elapsed = -1;
    }
    clock(next, elapsed, now);

    if (refresh) {
      String actions;
      actionsKnown = soap(transportUrl, transportType, "GetCurrentTransportActions", actions);
      actionList = actionsKnown ? xmlValue(actions, "Actions") : "";
    }
    if (actionsKnown) {
      const String& list = actionList;
      if (hasAction(list, "Pause") && next.state != "paused") next.controls |= Pause;
      if (hasAction(list, "Play") && next.state != "playing") next.controls |= Play;
      if (hasAction(list, "Previous")) next.controls |= Previous;
      if (hasAction(list, "Next")) next.controls |= Next;
      if (hasAction(list, "Seek") && next.position >= 0 && next.duration > 0 &&
          !next.positionEstimated) next.controls |= Seek;
    } else if (next.state == media.player.state) {
      next.controls |= media.player.controls & (Play | Pause | Previous | Next);
    }
  }
  String value = xmlValue(transport, "CurrentVolume");
  if (value.isEmpty() && !renderUrl.isEmpty()) {
    if (refresh) {
      String reply;
      volumeValue = soap(renderUrl, renderType, "GetVolume", reply, "<Channel>Master</Channel>") ?
                    xmlValue(reply, "CurrentVolume") : "";
    }
    value = volumeValue;
  }
  if (!renderUrl.isEmpty() && !value.isEmpty() && value.toInt() >= 0 && value.toInt() <= 100) {
    next.volume = value.toInt();
    next.controls |= Volume;
  }
  value = xmlValue(transport, "CurrentMute");
  if (value.isEmpty() && !renderUrl.isEmpty()) {
    if (refresh) {
      String reply;
      muteValue = soap(renderUrl, renderType, "GetMute", reply, "<Channel>Master</Channel>") ?
                  xmlValue(reply, "CurrentMute") : "";
    }
    value = muteValue;
  }
  if (!renderUrl.isEmpty() && !value.isEmpty()) {
    next.muted = value == "1" || value == "true";
    next.controls |= Mute;
  }

  media.player = std::move(next);
  media.updated = millis();
}

bool Upnp::command(Control action, int value) {
  extrasAt = 0;
  String reply;
  switch (action) {
    case Volume:
      return soap(renderUrl, renderType, "SetVolume", reply,
                  "<Channel>Master</Channel><DesiredVolume>" + String(value) + "</DesiredVolume>");
    case Mute:
      return soap(renderUrl, renderType, "SetMute", reply,
                  "<Channel>Master</Channel><DesiredMute>" + String(value) + "</DesiredMute>");
    case Previous: return soap(transportUrl, transportType, "Previous", reply);
    case Next: return soap(transportUrl, transportType, "Next", reply);
    case Seek:
      return soap(transportUrl, transportType, "Seek", reply,
                  "<Unit>REL_TIME</Unit><Target>" + soapTime(value) + "</Target>");
    case Play:
    case Pause: {
      if (soap(transportUrl, transportType, action == Play ? "Play" : "Pause", reply,
               action == Play ? "<Speed>1</Speed>" : "", 800)) return true;
      for (int attempt = 0; attempt < 2; ++attempt) {
        delay(120);
        if (soap(transportUrl, transportType, "GetTransportInfo", reply, "", 450) &&
            xmlValue(reply, "CurrentTransportState") == (action == Play ? "PLAYING" : "PAUSED_PLAYBACK")) return true;
      }
      return false;
    }
    default: return false;
  }
}
