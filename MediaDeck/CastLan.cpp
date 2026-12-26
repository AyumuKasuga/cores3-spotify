#include "CastLan.h"
#include <algorithm>
#include <cmath>

namespace {
constexpr char Platform[] = "receiver-0";
constexpr char ConnectionNs[] = "urn:x-cast:com.google.cast.tp.connection";
constexpr char HeartbeatNs[] = "urn:x-cast:com.google.cast.tp.heartbeat";
constexpr char ReceiverNs[] = "urn:x-cast:com.google.cast.receiver";
constexpr char MediaNs[] = "urn:x-cast:com.google.cast.media";
constexpr size_t MaxPacket = 65536;

void pushVar(std::vector<uint8_t>& out, uint32_t value) {
  while (value >= 128) {
    out.push_back((value & 127) | 128);
    value >>= 7;
  }
  out.push_back(value);
}

void pushField(std::vector<uint8_t>& out, unsigned field, const String& value) {
  pushVar(out, field * 8 + 2);
  pushVar(out, value.length());
  out.insert(out.end(), value.begin(), value.end());
}

bool popVar(const uint8_t*& cursor, const uint8_t* end, uint32_t& result) {
  result = 0;
  for (int shift = 0; shift < 32 && cursor < end; shift += 7) {
    const uint8_t byte = *cursor++;
    result |= uint32_t(byte & 127) << shift;
    if (!(byte & 128)) return true;
  }
  return false;
}

uint32_t packetSize(const uint8_t* bytes) {
  return uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | uint32_t(bytes[2]) << 8 | bytes[3];
}

int number(JsonVariantConst field) {
  if (!field.is<float>()) return -1;
  const float value = field.as<float>();
  return value >= 0 && value <= 3600000 ? int(value) : -1;
}

String castText(JsonVariantConst field) { return String(field | ""); }
}

void CastLan::discover(const Service& service) {
  address = service.address;
  port = service.port ? service.port : 8009;
  name = service.name;
}

void CastLan::close() {
  if (socket) socket->stop();
  socket.reset();
  incoming.clear();
  app = transport = "";
  mediaSession = -1;
  media.updated = 0;
  positionAt = 0;
  retry = millis() + 5500;
}

bool CastLan::send(const String& receiver, const char* channel, const String& body) {
  if (!socket) return false;
  std::vector<uint8_t> packet(4);
  packet.reserve(96 + body.length());
  packet.insert(packet.end(), {8, 0});
  pushField(packet, 2, "sender-mediadeck");
  pushField(packet, 3, receiver);
  pushField(packet, 4, channel);
  packet.insert(packet.end(), {40, 0});
  pushField(packet, 6, body);
  const uint32_t size = packet.size() - 4;
  for (int i = 0; i < 4; ++i) packet[i] = size >> (24 - 8 * i);
  return socket->write(packet.data(), packet.size()) == packet.size();
}

unsigned CastLan::request(const String& receiver, const char* channel, JsonDocument& data) {
  const unsigned id = ++sequence;
  data["requestId"] = id;
  String encoded;
  serializeJson(data, encoded);
  return send(receiver, channel, encoded) ? id : 0;
}

void CastLan::process(const char* body, size_t length, const String& channel, const String& from) {
  JsonDocument data;
  if (deserializeJson(data, body, length)) return;
  const String type = castText(data["type"]);
  lastHeartbeat = millis();
  const unsigned requestId = data["requestId"] | 0u;
  // Only the reply to the command being awaited decides its result.
  if (requestId && requestId == awaiting) {
    completed = requestId;
    accepted = type != "INVALID_REQUEST" && type != "INVALID_PLAYER_STATE" &&
               type != "ERROR" && type != "LOAD_FAILED";
  }

  if (channel == HeartbeatNs) {
    if (type == "PING") send(from, HeartbeatNs, "{\"type\":\"PONG\"}");
    return;
  }
  if (type == "CLOSE" && channel == ConnectionNs) {
    if (from == Platform) close();
    else if (from == transport) {
      transport = "";
      mediaSession = -1;
      media.player.state = "idle";
    }
    return;
  }
  if (type == "RECEIVER_STATUS") {
    const JsonVariantConst status = data["status"];
    const auto volume = status["volume"];
    Player& player = media.player;
    player.name = name;
    player.kind = "cast";
    if (volume["level"].is<float>()) {
      player.volume = std::clamp(int(roundf(float(volume["level"]) * 100)), 0, 100);
      player.controls |= Volume | Mute;
    }
    player.muted = volume["muted"] | false;
    media.updated = millis();
    const auto running = status["applications"][0];
    String next;
    for (JsonVariantConst service : running["namespaces"].as<JsonArrayConst>()) {
      if (castText(service["name"]) == MediaNs) next = castText(running["transportId"]);
    }
    app = castText(running["displayName"]);
    if (transport != next) {
      transport = next;
      mediaSession = -1;
      player.controls &= Volume | Mute;
      player.state = "idle";
      player.title = player.detail = player.artKey = player.source = "";
      player.duration = player.position = -1;
      if (!transport.isEmpty()) {
        send(transport, ConnectionNs, "{\"type\":\"CONNECT\",\"connType\":0}");
        JsonDocument get;
        get["type"] = "GET_STATUS";
        request(transport, MediaNs, get);
      }
    }
    return;
  }
  if (type != "MEDIA_STATUS" || from != transport || transport.isEmpty()) return;
  const JsonVariantConst status = data["status"][0];
  const JsonVariantConst item = status["media"];
  const JsonVariantConst tags = item["metadata"];
  Player& player = media.player;
  const int session = status["mediaSessionId"] | -1;
  const bool changed = session != mediaSession;
  mediaSession = session;
  player.state = castText(status["playerState"]);
  player.state.toLowerCase();
  if (player.state.isEmpty() || player.state == "idle") {
    player.state = "idle";
    player.title = player.detail = player.artKey = player.source = "";
    player.duration = player.position = -1;
  } else {
    player.source = app.isEmpty() ? "Google Cast" : app;
    if (!item.isNull() || changed) {
      player.title = castText(tags["title"]);
      player.detail = castText(tags["artist"]);
      if (player.detail.isEmpty()) player.detail = castText(tags["seriesTitle"]);
      if (player.detail.isEmpty()) player.detail = castText(tags["albumName"]);
      player.artKey = castText(tags["images"][0]["url"]);
      player.duration = number(item["duration"]);
    }
    if (status["currentTime"].is<float>() || changed) {
      player.position = number(status["currentTime"]);
      positionAt = millis();
    }
    if (castText(item["streamType"]) == "LIVE" && player.state == "playing") player.state = "live";
  }
  const unsigned audio = player.controls & (Volume | Mute);
  if (!player.active() || mediaSession < 0) player.controls = audio;
  else if (status["supportedMediaCommands"].is<unsigned>() || changed) {
    const unsigned supported = status["supportedMediaCommands"] | 0u;
    player.controls = audio;
    if (supported & 2 && player.duration > 0) player.controls |= Seek;
    if (supported & 64) player.controls |= Next;
    if (supported & 128) player.controls |= Previous;
    if (supported & 16384) player.controls |= Like;
    if ((supported & 1) && player.state != "paused") player.controls |= Pause;
  }
  if (player.state == "paused") {
    player.controls &= ~Pause;
    player.controls |= Play;
  } else if ((player.controls & Play) && player.active()) {
    player.controls &= ~Play;
    player.controls |= Pause;
  }
  media.updated = millis();
}

void CastLan::receive() {
  if (!socket) return;
  uint8_t bytes[1024];
  for (int chunks = 0; chunks < 12 && socket && socket->available(); ++chunks) {
    const int size = socket->read(bytes, std::min(int(sizeof(bytes)), socket->available()));
    if (size <= 0) break;
    incoming.insert(incoming.end(), bytes, bytes + size);
    while (incoming.size() >= 4) {
      const auto length = packetSize(incoming.data());
      if (!length || length > MaxPacket) { close(); return; }
      if (incoming.size() < length + 4) break;
      const uint8_t* read = incoming.data() + 4;
      const uint8_t* end = read + length;
      String channel, from;
      const char* payload = nullptr;
      size_t payloadLength = 0;
      while (read < end) {
        uint32_t field, value;
        if (!popVar(read, end, field) || !popVar(read, end, value)) break;
        if ((field & 7) == 0) continue;
        if ((field & 7) != 2 || value > size_t(end - read)) break;
        if (field / 8 == 2) from.concat(reinterpret_cast<const char*>(read), value);
        if (field / 8 == 4) channel.concat(reinterpret_cast<const char*>(read), value);
        if (field / 8 == 6) {
          payload = reinterpret_cast<const char*>(read);
          payloadLength = value;
        }
        read += value;
      }
      if (payload) process(payload, payloadLength, channel, from);
      if (!socket) return;
      incoming.erase(incoming.begin(), incoming.begin() + length + 4);
    }
  }
}

bool CastLan::poll(bool allowConnection) {
  if (!known()) return false;
  uint32_t now = millis();
  if (socket && (!socket->connected() || now - lastHeartbeat > 16000)) close();
  const bool connecting = !socket;
  if (connecting) {
    if (!allowConnection || (retry && int32_t(now - retry) < 0)) return false;
    socket = std::make_unique<NetworkClientSecure>();
    socket->setInsecure();  // Cast receivers use self-signed device certificates on the LAN.
    socket->setHandshakeTimeout(2);
    socket->setTimeout(300);
    if (!socket->connect(address, port, 380)) { close(); return true; }
    media.player = Player{};
    now = millis();
    lastPing = lastHeartbeat = now;
    lastRefresh = 0;
    if (!send(Platform, ConnectionNs, "{\"type\":\"CONNECT\",\"connType\":0}")) { close(); return true; }
  }
  if (now - lastPing > 4500) {
    if (!send(Platform, HeartbeatNs, "{\"type\":\"PING\"}")) { close(); return connecting; }
    lastPing = now;
  }
  if (!lastRefresh || now - lastRefresh > 2500) {
    JsonDocument data;
    data["type"] = "GET_STATUS";
    request(Platform, ReceiverNs, data);
    if (!transport.isEmpty()) request(transport, MediaNs, data);
    lastRefresh = now;
  }
  receive();
  return connecting;
}

bool CastLan::command(Control action, int value) {
  if (!connected()) return false;
  JsonDocument data;
  String target = transport;
  const char* channel = MediaNs;
  if (action == Volume || action == Mute) {
    // Receivers don't answer a request that changes nothing, such as more volume at 100%.
    if (action == Volume ? media.player.volume == value : media.player.muted == (value != 0)) return true;
    target = Platform;
    channel = ReceiverNs;
    data["type"] = "SET_VOLUME";
    if (action == Volume) data["volume"]["level"] = value / 100.0f;
    else data["volume"]["muted"] = value != 0;
  } else {
    if (target.isEmpty() || mediaSession < 0) return false;
    data["mediaSessionId"] = mediaSession;
    switch (action) {
      case Play: data["type"] = "PLAY"; break;
      case Pause: data["type"] = "PAUSE"; break;
      case Previous:
      case Next:
        data["type"] = "QUEUE_UPDATE";
        data["jump"] = action == Next ? 1 : -1;
        break;
      case Seek:
        data["type"] = "SEEK";
        data["currentTime"] = value;
        break;
      case Like:
        data["type"] = "USER_ACTION";
        data["userAction"] = "LIKE";
        break;
      default: return false;
    }
  }
  const auto id = request(target, channel, data);
  if (!id) return false;
  awaiting = id;
  bool ok = false;
  const uint32_t start = millis();
  const uint32_t timeout = action == Play ? PlayConfirmationMs : 750;
  while (millis() - start < timeout && socket) {
    // Keep normal status requests and heartbeats running during a slow resume.
    if (action == Play) poll(false);
    else receive();
    if (completed == id) {
      ok = accepted;
      break;
    }
    if ((action == Play && (media.player.state == "playing" || media.player.state == "live")) ||
        (action == Pause && media.player.state == "paused")) {
      ok = true;
      break;
    }
    delay(12);
  }
  awaiting = 0;
  return ok;
}
