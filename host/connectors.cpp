#include "connectors.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

#include "connectors_internal.hpp"
#include "feeds.hpp"
#include "host_tools.hpp"
#include "ics.hpp"

namespace fs = std::filesystem;

namespace opensurface::host {
using openui::json;

namespace {

// ───────────────────────── helpers ─────────────────────────

constexpr int kGraceCapMs = 60000;

std::string urlEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += static_cast<char>(c);
    else {
      o += '%';
      o += hex[c >> 4];
      o += hex[c & 15];
    }
  }
  return o;
}

std::string fmtCoord(double v) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.4f", v);
  return buf;
}

std::string str(const json& s, const char* key, const std::string& fallback = {}) {
  return s.is_object() && s.contains(key) && s[key].is_string() ? s[key].get<std::string>() : fallback;
}

long long num(const json& s, const char* key, long long fallback) {
  return s.is_object() && s.contains(key) && s[key].is_number_integer() ? s[key].get<long long>() : fallback;
}

bool enabledSection(const json& cfg, const std::string& id) {
  return cfg.is_object() && cfg.contains(id) && cfg[id].is_object() && cfg[id].contains("enabled") && cfg[id]["enabled"].is_boolean() &&
         cfg[id]["enabled"].get<bool>();
}

// Problems that prevent a connector from working. A refresh interval below the floor is not one:
// it is clamped (and doctor reports it).
std::vector<std::string> blockingIssues(const std::string& id, const json& section) {
  std::vector<std::string> out;
  for (auto& m : validateConnector(id, section))
    if (m.compare(0, 15, "refreshSeconds:") != 0) out.push_back(m);
  return out;
}

int clampRefresh(const json& section, int fallback) {
  const long long v = num(section, "refreshSeconds", fallback);
  return static_cast<int>(std::max<long long>(kMinRefreshSeconds, std::min<long long>(kMaxRefreshSeconds, v)));
}

// Everything a job needs, copied so it can run on its own thread.
struct Ctx {
  json section;
  json network;
  ConnectorEnv env;

  HttpLimits limits() const {
    HttpLimits l;
    l.connectTimeoutSec = static_cast<int>(std::max<long long>(1, std::min<long long>(30, num(network, "connectTimeoutSec", l.connectTimeoutSec))));
    l.totalTimeoutSec = static_cast<int>(std::max<long long>(2, std::min<long long>(60, num(network, "totalTimeoutSec", l.totalTimeoutSec))));
    l.maxBodyBytes = static_cast<size_t>(std::max<long long>(16384, std::min<long long>(4 << 20, num(network, "maxBytes", static_cast<long long>(l.maxBodyBytes)))));
    return l;
  }
  std::time_t now() const { return env.now ? env.now() : std::time(nullptr); }
  HttpResponse get(const std::string& url) const {
    HttpRequest r;
    r.url = url;
    r.headers = {"Accept: */*"};
    r.limits = limits();
    if (section.is_object() && section.contains("urlEnv") && section["urlEnv"].is_string()) r.scrubEnv.push_back(section["urlEnv"].get<std::string>());
    return env.fetch ? env.fetch(r) : httpGet(r);
  }
};

struct Outcome {
  bool ok = false;
  json data;
  std::shared_ptr<const std::string> blob;
  std::string error;
  int retryAfter = 0;
};

Outcome failure(const HttpResponse& r) {
  Outcome o;
  o.error = r.message.empty() ? std::string("request failed") : r.message;
  o.retryAfter = r.retryAfterSeconds;
  return o;
}

Outcome failure(std::string message) {
  Outcome o;
  o.error = std::move(message);
  return o;
}

// Nesting above 64 levels in a document from the network is refused before parsing.
bool nestingOk(const std::string& s, int maxDepth = 64) {
  int depth = 0;
  bool inStr = false, esc = false;
  for (char c : s) {
    if (inStr) {
      if (esc) esc = false;
      else if (c == '\\') esc = true;
      else if (c == '"') inStr = false;
    } else if (c == '"') inStr = true;
    else if (c == '[' || c == '{') {
      if (++depth > maxDepth) return false;
    } else if (c == ']' || c == '}') --depth;
  }
  return true;
}

bool parseJsonBody(const std::string& body, json& out) {
  if (!nestingOk(body)) return false;
  try {
    out = json::parse(body);
    return true;
  } catch (...) {
    return false;
  }
}

// The address a section points at: its public url, or the value of the environment variable.
// `error` is filled when the address is missing or refused; it never contains the address.
bool resolveUrl(const Ctx& c, std::string& url, std::string& error) {
  const std::string pub = str(c.section, "url");
  if (!pub.empty()) {
    url = pub;
  } else {
    std::string name;
    url = connectorUrlFromEnv(c.section, c.env, &name);
    if (name.empty()) {
      error = "no address configured";
      return false;
    }
    if (url.empty()) {
      error = "environment variable " + name + " is not set";
      return false;
    }
  }
  std::string reason;
  if (!connectorUrlAllowed(url, reason)) {
    error = (str(c.section, "urlEnv").empty() ? "" : "the address in " + str(c.section, "urlEnv") + " was refused: ") + reason;
    return false;
  }
  return true;
}

// ───────────────────────── weather ─────────────────────────

struct WmoText {
  int code;
  const char* text;
};
const WmoText kWmo[] = {{0, "Clear sky"}, {1, "Mainly clear"}, {2, "Partly cloudy"}, {3, "Overcast"}, {45, "Fog"},
                        {48, "Depositing rime fog"}, {51, "Light drizzle"}, {53, "Moderate drizzle"}, {55, "Dense drizzle"},
                        {56, "Light freezing drizzle"}, {57, "Dense freezing drizzle"}, {61, "Slight rain"}, {63, "Moderate rain"},
                        {65, "Heavy rain"}, {66, "Light freezing rain"}, {67, "Heavy freezing rain"}, {71, "Slight snowfall"},
                        {73, "Moderate snowfall"}, {75, "Heavy snowfall"}, {77, "Snow grains"}, {80, "Slight rain showers"},
                        {81, "Moderate rain showers"}, {82, "Violent rain showers"}, {85, "Slight snow showers"},
                        {86, "Heavy snow showers"}, {95, "Thunderstorm"}, {96, "Thunderstorm with slight hail"},
                        {97, "Heavy thunderstorm"}, {99, "Thunderstorm with heavy hail"}};

Outcome weatherJob(const Ctx& c, json& scratch) {
  const std::string geoBase = str(c.section, "geocodingBaseUrl").empty() ? "https://geocoding-api.open-meteo.com" : str(c.section, "geocodingBaseUrl");
  const std::string base = str(c.section, "baseUrl").empty() ? "https://api.open-meteo.com" : str(c.section, "baseUrl");
  double lat = 0, lon = 0;
  std::string place = str(c.section, "city"), country, region;
  if (c.section.contains("latitude") && c.section.contains("longitude")) {
    lat = c.section["latitude"].get<double>();
    lon = c.section["longitude"].get<double>();
  } else if (scratch.contains("lat")) {
    lat = scratch["lat"].get<double>();
    lon = scratch["lon"].get<double>();
    place = scratch.value("name", place);
    country = scratch.value("country", "");
    region = scratch.value("region", "");
  } else {
    const std::string city = str(c.section, "city");
    const HttpResponse g = c.get(geoBase + "/v1/search?name=" + urlEncode(city) + "&count=1&language=en&format=json");
    if (!g.ok()) return failure(g);
    json doc;
    if (!parseJsonBody(g.body, doc) || !doc.is_object()) return failure("the geocoding answer is not valid JSON");
    if (doc.value("error", false)) return failure("geocoding service error: " + detail::sanitizeUtf8(doc.value("reason", "unknown")).substr(0, 120));
    if (!doc.contains("results") || !doc["results"].is_array() || doc["results"].empty()) return failure("city not found: " + city);
    const json& r0 = doc["results"][0];
    if (!r0.is_object() || !r0.contains("latitude") || !r0["latitude"].is_number() || !r0.contains("longitude") || !r0["longitude"].is_number())
      return failure("the geocoding answer has no coordinates");
    lat = r0["latitude"].get<double>();
    lon = r0["longitude"].get<double>();
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180) return failure("the geocoding answer has invalid coordinates");
    place = r0.value("name", city);
    country = r0.value("country", "");
    region = r0.value("admin1", "");
    scratch = json{{"lat", lat}, {"lon", lon}, {"name", place}, {"country", country}, {"region", region}};
  }
  const bool imperial = str(c.section, "units", "metric") == "imperial";
  std::string url = base + "/v1/forecast?latitude=" + fmtCoord(lat) + "&longitude=" + fmtCoord(lon) +
                    "&current=temperature_2m,relative_humidity_2m,apparent_temperature,precipitation,weather_code,wind_speed_10m" +
                    "&daily=temperature_2m_max,temperature_2m_min,weather_code&timezone=auto&forecast_days=3";
  if (imperial) url += "&temperature_unit=fahrenheit&wind_speed_unit=mph&precipitation_unit=inch";
  const HttpResponse f = c.get(url);
  if (!f.ok()) return failure(f);
  json doc;
  if (!parseJsonBody(f.body, doc) || !doc.is_object()) return failure("the forecast answer is not valid JSON");
  if (doc.value("error", false)) return failure("weather service error: " + detail::sanitizeUtf8(doc.value("reason", "unknown")).substr(0, 120));
  if (!doc.contains("current") || !doc["current"].is_object() || !doc["current"].contains("temperature_2m") || !doc["current"]["temperature_2m"].is_number())
    return failure("the forecast answer has no current conditions");
  const json& cur = doc["current"];
  auto number = [&](const json& o, const char* k) -> json { return o.contains(k) && o[k].is_number() ? o[k] : json(nullptr); };
  const int code = cur.contains("weather_code") && cur["weather_code"].is_number() ? cur["weather_code"].get<int>() : -1;
  json d = {{"city", place}, {"country", country}, {"region", region}, {"latitude", lat}, {"longitude", lon},
            {"temperature", number(cur, "temperature_2m")}, {"apparent", number(cur, "apparent_temperature")},
            {"humidity", number(cur, "relative_humidity_2m")}, {"windSpeed", number(cur, "wind_speed_10m")},
            {"precipitation", number(cur, "precipitation")}, {"code", code}, {"description", weatherCodeText(code)},
            {"unit", imperial ? "\xC2\xB0" "F" : "\xC2\xB0" "C"}, {"windUnit", imperial ? "mph" : "km/h"},
            {"precipitationUnit", imperial ? "in" : "mm"}, {"observedAt", cur.value("time", "")},
            {"attribution", "Weather data by Open-Meteo.com (CC BY 4.0)"}};
  json forecast = json::array();
  if (doc.contains("daily") && doc["daily"].is_object() && doc["daily"].contains("time") && doc["daily"]["time"].is_array()) {
    const json& dl = doc["daily"];
    for (size_t i = 0; i < dl["time"].size() && i < 3; ++i) {
      auto at = [&](const char* k) -> json { return dl.contains(k) && dl[k].is_array() && i < dl[k].size() && dl[k][i].is_number() ? dl[k][i] : json(nullptr); };
      const int dc = at("weather_code").is_number() ? at("weather_code").get<int>() : -1;
      forecast.push_back(json{{"date", dl["time"][i]}, {"high", at("temperature_2m_max")}, {"low", at("temperature_2m_min")},
                              {"code", dc}, {"description", weatherCodeText(dc)}});
    }
  }
  d["forecast"] = forecast;
  d["high"] = forecast.empty() ? json(nullptr) : forecast[0]["high"];
  d["low"] = forecast.empty() ? json(nullptr) : forecast[0]["low"];
  Outcome o;
  o.ok = true;
  o.data = d;
  return o;
}

// ───────────────────────── feeds ─────────────────────────

json feedItemJson(const FeedItem& it) {
  // `date`/`time` are for display (a widget has no string slicing): "2030-12-03" and "10:30", empty when unknown.
  const bool iso = it.published.size() >= 16 && it.published[4] == '-' && it.published[10] == 'T';
  return json{{"title", it.title}, {"link", it.link}, {"published", it.published}, {"summary", it.summary}, {"author", it.author},
              {"date", iso ? it.published.substr(0, 10) : std::string()}, {"time", iso ? it.published.substr(11, 5) : std::string()}};
}

Outcome newsJob(const Ctx& c) {
  std::string url, err;
  if (!resolveUrl(c, url, err)) return failure(err);
  const HttpResponse r = c.get(url);
  if (!r.ok()) return failure(r);
  Feed feed;
  FeedLimits lim;
  lim.maxItems = static_cast<size_t>(std::max<long long>(1, std::min<long long>(20, num(c.section, "maxItems", 8))));
  std::string perr;
  if (!parseFeed(r.body, lim, feed, perr)) return failure("the answer is " + perr);
  json items = json::array();
  for (const auto& it : feed.items) {
    json j = feedItemJson(it);
    j.erase("author");
    items.push_back(j);
  }
  Outcome o;
  o.ok = true;
  o.data = json{{"title", feed.title}, {"kind", feed.kind}, {"items", items}, {"count", items.size()}};
  return o;
}

// "owner/name[@branch]" -> pieces.
void splitRepo(const std::string& r, std::string& path, std::string& branch) {
  const size_t at = r.find('@');
  path = r.substr(0, at);
  branch = at == std::string::npos ? "main" : r.substr(at + 1);
}

Outcome githubJob(const Ctx& c, bool commits) {
  const std::string base = str(c.section, "baseUrl").empty() ? "https://github.com" : str(c.section, "baseUrl");
  const size_t maxItems = static_cast<size_t>(std::max<long long>(1, std::min<long long>(20, num(c.section, "maxItems", 5))));
  struct Row {
    FeedItem item;
    std::string repo;
  };
  std::vector<Row> rows;
  int failed = 0;
  std::string firstError;
  int retryAfter = 0;
  size_t repos = 0;
  for (const auto& rj : c.section["repos"]) {
    ++repos;
    std::string path, branch;
    splitRepo(rj.get<std::string>(), path, branch);
    const std::string url = base + "/" + path + (commits ? "/commits/" + branch + ".atom" : "/releases.atom");
    const HttpResponse r = c.get(url);
    Feed feed;
    std::string perr;
    FeedLimits lim;
    lim.maxItems = maxItems;
    if (!r.ok()) {
      ++failed;
      if (firstError.empty()) firstError = r.message;
      retryAfter = std::max(retryAfter, r.retryAfterSeconds);
    } else if (!parseFeed(r.body, lim, feed, perr)) {
      ++failed;
      if (firstError.empty()) firstError = "the answer is " + perr;
    } else {
      for (auto& it : feed.items) rows.push_back({std::move(it), path});
    }
  }
  if (failed > 0 && failed == static_cast<int>(repos)) {
    Outcome o = failure(firstError);
    o.retryAfter = retryAfter;
    return o;
  }
  std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.item.publishedUnix > b.item.publishedUnix; });
  if (rows.size() > maxItems) rows.resize(maxItems);
  json items = json::array();
  for (const auto& r : rows) {
    json j = feedItemJson(r.item);
    j["repo"] = r.repo;
    items.push_back(j);
  }
  Outcome o;
  o.ok = true;
  o.data = json{{"items", items}, {"count", items.size()}, {"partialErrors", failed}};
  return o;
}

// ───────────────────────── calendar link and JSON source ─────────────────────────

Outcome calendarJob(const Ctx& c) {
  std::string url, err;
  if (!resolveUrl(c, url, err)) return failure(err);
  const HttpResponse r = c.get(url);
  if (!r.ok()) return failure(r);
  if (!looksLikeIcs(r.body)) return failure("the answer is not an iCalendar file");
  Outcome o;
  o.ok = true;
  o.blob = std::make_shared<const std::string>(r.body);
  o.data = json::object();
  return o;
}

Outcome jsonJob(const Ctx& c) {
  std::string url, err;
  if (!resolveUrl(c, url, err)) return failure(err);
  const HttpResponse r = c.get(url);
  if (!r.ok()) return failure(r);
  json doc;
  if (!parseJsonBody(r.body, doc)) return failure("the answer is not valid JSON (or is nested too deeply)");
  json values = json::object();
  json missing = json::array();
  for (auto it = c.section["values"].begin(); it != c.section["values"].end(); ++it) {
    json v;
    if (extractJsonPath(doc, it.value().get<std::string>(), v) && !v.is_object() && !v.is_array()) {
      if (v.is_string()) {
        v = truncateUtf8(detail::sanitizeUtf8(v.get<std::string>()), 200);
      }
      values[it.key()] = v;
    } else {
      values[it.key()] = nullptr;
      missing.push_back(it.key());
    }
  }
  Outcome o;
  o.ok = true;
  o.data = json{{"values", values}, {"missing", missing}};
  return o;
}

}  // namespace

std::string weatherCodeText(int code) {
  for (const auto& w : kWmo)
    if (w.code == code) return w.text;
  return {};
}

// ───────────────────────── hub ─────────────────────────

namespace {

struct Source {
  std::string id;      // module id (status)
  int ttl = 600;
  std::mutex m;
  std::condition_variable cv;
  bool inFlight = false;
  bool hasData = false;
  json data;
  std::shared_ptr<const std::string> blob;
  long long fetchedAt = 0;
  long long nextAttempt = 0;
  int failures = 0;
  std::string error;  // error of the last attempt, empty after a success
  json scratch;       // job-private memory (resolved coordinates)
  std::function<Outcome(json&)> job;
};

struct Sync {
  std::mutex m;
  std::condition_variable cv;
  int running = 0;
};

}  // namespace

struct ConnectorHub::Impl {
  json cfg;
  ConnectorEnv env;
  std::string dir;
  std::map<std::string, std::shared_ptr<Source>> sources;  // by tool
  std::map<std::string, std::string> configErrors;         // module id -> first blocking problem
  std::shared_ptr<Sync> sync = std::make_shared<Sync>();
  size_t todoMax = 100, notesMax = 16384;

  long long now() const { return static_cast<long long>(env.now ? env.now() : std::time(nullptr)); }

  void launch(const std::shared_ptr<Source>& s) {  // s->m is held by the caller
    s->inFlight = true;
    {
      std::lock_guard<std::mutex> g(sync->m);
      ++sync->running;
    }
    auto nowFn = env.now;
    auto sy = sync;
    std::thread([s, sy, nowFn]() {
      json scratch;
      {
        std::lock_guard<std::mutex> g(s->m);
        scratch = s->scratch;
      }
      Outcome o;
      try {
        o = s->job(scratch);
      } catch (...) {
        o = failure("internal error while fetching");
      }
      if (o.ok) detail::scrubJsonStrings(o.data);
      {
        std::lock_guard<std::mutex> g(s->m);
        const long long t = static_cast<long long>(nowFn ? nowFn() : std::time(nullptr));
        s->scratch = scratch;
        if (o.ok) {
          s->data = std::move(o.data);
          s->blob = std::move(o.blob);
          s->hasData = true;
          s->fetchedAt = t;
          s->error.clear();
          s->failures = 0;
          s->nextAttempt = 0;
        } else {
          s->error = detail::sanitizeUtf8(o.error);
          ++s->failures;
          const long long backoff = std::min<long long>(1800, 60LL << std::min(s->failures - 1, 5));
          s->nextAttempt = t + std::max<long long>(backoff, std::min(o.retryAfter, 3600));
        }
        s->inFlight = false;
        s->cv.notify_all();
      }
      {
        std::lock_guard<std::mutex> g(sy->m);
        --sy->running;
        sy->cv.notify_all();
      }
    }).detach();
  }

  // The cached answer of a source, starting a refresh when it is due. False: no data (yet).
  bool read(const std::shared_ptr<Source>& s, json& data, std::shared_ptr<const std::string>* blob, bool& stale, std::string& err,
            long long& fetchedAt) {
    std::unique_lock<std::mutex> lock(s->m);
    const long long t = now();
    const bool fresh = s->hasData && t < s->fetchedAt + s->ttl;
    if (!fresh && !s->inFlight && t >= s->nextAttempt) launch(s);
    if (!s->hasData && s->inFlight && env.firstFetchGraceMs > 0)
      s->cv.wait_for(lock, std::chrono::milliseconds(std::min(env.firstFetchGraceMs, kGraceCapMs)), [&] { return !s->inFlight; });
    if (!s->hasData) return false;
    data = s->data;
    if (blob) *blob = s->blob;
    stale = now() >= s->fetchedAt + s->ttl;
    err = s->error;
    fetchedAt = s->fetchedAt;
    return true;
  }

  json decorate(json data, bool stale, const std::string& err, long long fetchedAt) const {
    data["status"] = stale ? "stale" : "ok";
    data["sample"] = false;
    data["stale"] = stale;
    data["updatedUnix"] = fetchedAt;
    data["updatedAt"] = formatIsoUtc(fetchedAt);
    if (!err.empty()) data["error"] = err;
    return data;
  }
};


ConnectorHub::ConnectorHub(json cfg, ConnectorEnv env) : impl_(std::make_shared<Impl>()) {
  Impl& im = *impl_;
  im.cfg = cfg.is_object() ? std::move(cfg) : json::object();
  im.env = std::move(env);
  im.dir = im.env.configDir.empty() ? defaultConfigDir() : im.env.configDir;
  const json network = im.cfg.contains("network") && im.cfg["network"].is_object() ? im.cfg["network"] : json::object();

  for (const std::string id : {"weather", "news", "github", "calendar-link", "json-source", "todo", "notes"}) {
    if (!enabledSection(im.cfg, id)) continue;
    const json& section = im.cfg[id];
    const auto issues = blockingIssues(id, section);
    if (!issues.empty()) {
      im.configErrors[id] = issues.front();
      continue;
    }
    Ctx ctx{section, network, im.env};
    auto make = [&](const std::string& tool, std::function<Outcome(const Ctx&, json&)> job, int dflt) {
      auto s = std::make_shared<Source>();
      s->id = id;
      s->ttl = clampRefresh(section, dflt);
      s->job = [ctx, job = std::move(job)](json& scratch) { return job(ctx, scratch); };
      im.sources[tool] = s;
    };
    if (id == "weather") make("weather.now", [](const Ctx& c, json& sc) { return weatherJob(c, sc); }, 600);
    else if (id == "news") make("news.latest", [](const Ctx& c, json&) { return newsJob(c); }, 900);
    else if (id == "github") {
      make("github.releases", [](const Ctx& c, json&) { return githubJob(c, false); }, 1800);
      make("github.commits", [](const Ctx& c, json&) { return githubJob(c, true); }, 1800);
    } else if (id == "calendar-link") make("calendar.link", [](const Ctx& c, json&) { return calendarJob(c); }, 900);
    else if (id == "json-source") make("json.values", [](const Ctx& c, json&) { return jsonJob(c); }, 300);
    else if (id == "todo") im.todoMax = static_cast<size_t>(num(section, "maxItems", 100));
    else if (id == "notes") im.notesMax = static_cast<size_t>(num(section, "maxBytes", 16384));
  }
}

ConnectorHub::~ConnectorHub() {
  // A fetch in flight is bounded by its own timeouts; do not hold the process for long.
  std::unique_lock<std::mutex> lock(impl_->sync->m);
  impl_->sync->cv.wait_for(lock, std::chrono::milliseconds(1500), [&] { return impl_->sync->running == 0; });
}

bool ConnectorHub::answers(const std::string& tool) const {
  const Impl& im = *impl_;
  if (im.sources.count(tool)) return true;
  if (tool == "connectors.status") return !connectorTools(im.cfg).empty();
  if (tool == "todo.list" || tool == "todo.add" || tool == "todo.toggle" || tool == "todo.remove" || tool == "todo.clear_done")
    return enabledSection(im.cfg, "todo") && !im.configErrors.count("todo");
  if (tool == "notes.read" || tool == "notes.write") return enabledSection(im.cfg, "notes") && !im.configErrors.count("notes");
  return false;
}

bool ConnectorHub::call(const std::string& tool, const json& args, json& result) {
  Impl& im = *impl_;
  if (!answers(tool)) return false;
  const bool noArgs = args.is_null() || (args.is_object() && args.empty());
  if (tool == "connectors.status") {
    if (!noArgs) return false;
    result = status();
    return true;
  }
  if (tool.compare(0, 5, "todo.") == 0) {
    bool accepted = true;
    result = detail::todoCall(tool, args, im.dir, im.todoMax, accepted);
    return accepted;
  }
  if (tool.compare(0, 6, "notes.") == 0) {
    bool accepted = true;
    result = detail::notesCall(tool, args, im.dir, im.notesMax, accepted);
    return accepted;
  }
  if (!noArgs) return false;  // network tools never take an argument: the address is configuration
  const auto s = im.sources.at(tool);
  json data;
  std::shared_ptr<const std::string> blob;
  bool stale = false;
  std::string err;
  long long fetchedAt = 0;
  if (!im.read(s, data, &blob, stale, err, fetchedAt)) return false;
  if (tool == "calendar.link") {
    IcsReport rep;
    json events = calendarEventsToJson(parseIcsEvents(blob ? *blob : std::string(), static_cast<std::time_t>(im.now()), 5, &rep));
    detail::scrubJsonStrings(events);
    events["source"] = "link";
    events["unsupportedRecurrence"] = rep.unsupportedRecurrence;
    events["unknownTimezone"] = rep.unknownTimezone;
    result = im.decorate(events, stale, err, fetchedAt);
    return true;
  }
  result = im.decorate(std::move(data), stale, err, fetchedAt);
  return true;
}

bool ConnectorHub::waitIdle(int timeoutMs) {
  std::unique_lock<std::mutex> lock(impl_->sync->m);
  return impl_->sync->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return impl_->sync->running == 0; });
}

json ConnectorHub::status() const {
  const Impl& im = *impl_;
  json mods = json::array();
  for (const std::string id : {"weather", "news", "github", "calendar-link", "json-source", "todo", "notes"}) {
    if (!enabledSection(im.cfg, id)) continue;
    json m = {{"id", id}};
    if (const auto ce = im.configErrors.find(id); ce != im.configErrors.end()) {
      m["status"] = "error";
      m["error"] = ce->second;
    } else if (id == "todo" || id == "notes") {
      const std::string p = id == "todo" ? detail::todoProblem(im.dir) : detail::notesProblem(im.dir);
      m["status"] = p.empty() ? "ok" : "error";
      if (!p.empty()) m["error"] = p;
    } else {
      // The first source of the module stands for it (github has two tools, one configuration).
      std::string worst = "ok", err;
      long long updated = 0;
      bool any = false;
      for (const auto& [tool, s] : im.sources) {
        if (s->id != id) continue;
        std::lock_guard<std::mutex> g(s->m);
        any = true;
        std::string st;
        if (!s->hasData) st = s->inFlight ? "loading" : (s->error.empty() ? "idle" : "error");
        else st = im.now() >= s->fetchedAt + s->ttl ? "stale" : "ok";
        if (!s->error.empty() && err.empty()) err = s->error;
        if (s->hasData) updated = std::max(updated, s->fetchedAt);
        if (st != "ok") worst = st;
      }
      if (!any) worst = "idle";
      m["status"] = worst;
      if (!err.empty()) m["error"] = err;
      if (updated) m["updatedAt"] = formatIsoUtc(updated);
    }
    mods.push_back(m);
  }
  json out = {{"modules", mods}, {"status", "ok"}, {"sample", false}};
  detail::scrubJsonStrings(out);
  return out;
}

openui::ToolFn hubToolFn(std::shared_ptr<ConnectorHub> hub) {
  return [hub](const std::string& tool, const json& args, json& result) { return hub && hub->call(tool, args, result); };
}

// ───────────────────────── tool list ─────────────────────────

std::vector<HostToolInfo> connectorTools(const json& cfg) {
  std::vector<HostToolInfo> out;
  const std::string common = "status, sample, stale, updatedAt";
  auto usable = [&](const std::string& id) { return enabledSection(cfg, id) && blockingIssues(id, cfg[id]).empty(); };
  if (usable("weather"))
    out.push_back({"weather.now", "{city, country, temperature, apparent, humidity, windSpeed, precipitation, code, description, unit, windUnit, high, low, forecast: [{date, high, low, code, description}], " + common + "}"});
  if (usable("news")) out.push_back({"news.latest", "{title, items: [{title, link, published, date, time, summary}], count, " + common + "}"});
  if (usable("github")) {
    out.push_back({"github.releases", "{items: [{repo, title, link, published, date, time, author, summary}], count, " + common + "}"});
    out.push_back({"github.commits", "{items: [{repo, title, link, published, date, time, author, summary}], count, " + common + "}"});
  }
  if (usable("calendar-link")) out.push_back({"calendar.link", "{events: [{summary, start, end, location, date, time, allDay}], count, " + common + "}"});
  if (usable("json-source")) out.push_back({"json.values", "{values: {<name>: value}, missing, " + common + "}"});
  if (usable("todo")) {
    out.push_back({"todo.list", "{items: [{id, text, done}], count, openCount, doneCount, status}"});
    const std::string result = "{ok, items: [{id, text, done}], count, openCount, doneCount, status}";
    out.push_back({"todo.add", result, "{text: string}", true});
    out.push_back({"todo.toggle", result, "{id: integer}", true});
    out.push_back({"todo.remove", result, "{id: integer}", true});
    out.push_back({"todo.clear_done", result, "{}", true});
  }
  if (usable("notes")) {
    out.push_back({"notes.read", "{text, bytes, maxBytes, status}"});
    out.push_back({"notes.write", "{ok, text, bytes, maxBytes, status}", "{text: string}", true});
  }
  if (!out.empty()) out.push_back({"connectors.status", "{modules: [{id, status, error, updatedAt}]}"});
  return out;
}

// ───────────────────────── modules: check and connection test ─────────────────────────

namespace {

std::string repairFor(const std::string& id) {
  if (id == "todo" || id == "notes") return "check that the config directory is writable and that " + id + ".json is valid JSON (or delete it)";
  return "edit " + id + " on the Modules screen in opensurface setup, then run doctor again";
}

ConnectorEnv toConnectorEnv(const ModuleEnv& e) {
  ConnectorEnv c;
  c.configDir = e.configDir;
  c.fetch = e.fetch;
  c.getenv = e.getenv;
  return c;
}

json sectionOf(const json& cfg, const std::string& id) {
  if (cfg.is_object() && cfg.contains(id) && cfg[id].is_object()) return cfg[id];
  return defaultConnectorSection(id);
}

json networkOf(const json& cfg) {
  return cfg.is_object() && cfg.contains("network") && cfg["network"].is_object() ? cfg["network"] : json::object();
}

ModuleResult clockCheck(const ModuleEnv& env) {
  json r;
  bool ok;
  if (env.toolCall) ok = env.toolCall("clock.now", json::object(), r);
  else {
    HostTools tools;
    ok = tools.call("clock.now", json::object(), r);
  }
  if (!ok) return {false, "clock.now failed", "reset with: opensurface reset system-tools, then run doctor again"};
  return {true, "clock.now responds (connection test not needed)", ""};
}

}  // namespace

ModuleResult connectorCheck(const std::string& id, const json& cfg, const ModuleEnv& env) {
  if (id == "clock") return clockCheck(env);
  const json section = sectionOf(cfg, id);
  const auto issues = validateConnector(id, section);
  if (!issues.empty()) {
    std::string msg = "invalid configuration: " + issues.front();
    if (issues.size() > 1) msg += " (+" + std::to_string(issues.size() - 1) + " more)";
    return {false, msg, repairFor(id)};
  }
  if (!section.contains("enabled") || !section["enabled"].is_boolean() || !section["enabled"].get<bool>())
    return {true, "not enabled (optional)", ""};
  const std::string dir = env.configDir.empty() ? defaultConfigDir() : env.configDir;
  if (id == "todo" || id == "notes") {
    const std::string problem = id == "todo" ? detail::todoProblem(dir) : detail::notesProblem(dir);
    if (!problem.empty()) return {false, problem, repairFor(id)};
  } else {
    ConnectorEnv ce = toConnectorEnv(env);
    Ctx ctx{section, networkOf(cfg), ce};
    if (id != "weather" && id != "github") {
      std::string url, err;
      if (!resolveUrl(ctx, url, err)) {
        std::string name = str(section, "urlEnv");
        return {false, err, name.empty() ? repairFor(id) : "set " + name + " in the environment that starts opensurface (never in connectors.json), then run doctor again"};
      }
    }
  }
  if (env.testConnections) return connectorConnectionTest(id, cfg, env);
  return {true, "configuration valid (connection not tested)", ""};
}

ModuleResult connectorConnectionTest(const std::string& id, const json& cfg, const ModuleEnv& env) {
  if (id == "clock") return clockCheck(env);
  const json section = sectionOf(cfg, id);
  if (const auto issues = validateConnector(id, section); !issues.empty()) return {false, "invalid configuration: " + issues.front(), repairFor(id)};
  if (!section.contains("enabled") || !section["enabled"].is_boolean() || !section["enabled"].get<bool>())
    return {false, "not enabled: nothing to test", "enable " + id + " on the Modules screen in opensurface setup"};
  const std::string dir = env.configDir.empty() ? defaultConfigDir() : env.configDir;
  if (id == "todo" || id == "notes") {
    const std::string problem = id == "todo" ? detail::todoProblem(dir) : detail::notesProblem(dir);
    if (!problem.empty()) return {false, "connection test failed: " + problem, repairFor(id)};
    std::error_code ec;
    fs::create_directories(dir, ec);
    static std::atomic<unsigned> sequence{0};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto probe = fs::path(dir) / (".connector-probe-" + std::to_string(now) + "-" + std::to_string(sequence++));
    if (ec || !fs::create_directory(probe, ec)) return {false, "connection test failed: config directory is not writable", repairFor(id)};
    fs::remove(probe, ec);
    if (ec) return {false, "connection test failed: cannot remove temporary probe directory", repairFor(id)};
    return {true, "connection tested: the config directory is writable", ""};
  }
  ConnectorEnv ce = toConnectorEnv(env);
  Ctx ctx{section, networkOf(cfg), ce};
  Outcome o;
  json scratch;
  std::string detailText;
  if (id == "weather") o = weatherJob(ctx, scratch);
  else if (id == "news") o = newsJob(ctx);
  else if (id == "github") o = githubJob(ctx, false);
  else if (id == "calendar-link") o = calendarJob(ctx);
  else if (id == "json-source") o = jsonJob(ctx);
  else return {false, "unknown connector", ""};
  if (!o.ok) {
    std::string repair = "check the address, your network and the service status; transient errors (429, 5xx) clear on their own";
    if (id == "weather") repair = "check the city name and your network; Open-Meteo may be rate limiting (free tier: 10,000 calls a day)";
    return {false, "connection test failed: " + detail::sanitizeUtf8(o.error), repair};
  }
  if (id == "weather") detailText = o.data.value("city", "") + ": " + o.data.value("description", "");
  else if (id == "news") detailText = std::to_string(o.data.value("count", 0)) + " item(s)";
  else if (id == "github") detailText = std::to_string(o.data.value("count", 0)) + " item(s)";
  else if (id == "calendar-link") {
    const auto events = parseIcsEvents(o.blob ? *o.blob : std::string(), std::time(nullptr), 5);
    detailText = std::to_string(events.size()) + " upcoming event(s)";
  } else if (id == "json-source") {
    const size_t missing = o.data["missing"].size(), total = o.data["values"].size();
    if (missing == total) return {false, "connection test failed: none of the configured paths matched the answer", "check the paths in values (example: data.items[0].price)"};
    detailText = std::to_string(total - missing) + " of " + std::to_string(total) + " value(s) found";
  }
  return {true, "connection tested: " + detail::sanitizeUtf8(detailText), ""};
}

}  // namespace opensurface::host
