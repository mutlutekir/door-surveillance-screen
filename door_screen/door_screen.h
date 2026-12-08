#pragma once
// Door Surveillance Screen - helper functions
// - Watch Home Assistant entity states and keep them in a cache
//   (settings can change at runtime without a reboot)
// - Configuration menus: single-select and multi-select (✓ marked) selects
// - Time zone conversion, on-screen button action, weather icons/texts

#include "esphome.h"
#include "esphome/core/time.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace door_screen {

static const char *const NONE = "— None —";
static const char *const CHECK = "✓ ";

// ---------------------------------------------------------------------------
// String helpers
// ---------------------------------------------------------------------------
inline std::string to_string(const std::string &s) { return s; }
inline std::string to_string(const esphome::StringRef &s) { return std::string(s.c_str(), s.size()); }

inline bool starts_with(const std::string &s, const char *prefix) {
  size_t n = strlen(prefix);
  return s.size() >= n && s.compare(0, n, prefix) == 0;
}

// "✓ Name (domain.object)" or "Name (domain.object)" -> "domain.object". Anything else -> "".
inline std::string id_from_option(const std::string &option) {
  if (option.empty() || option == NONE) return "";
  if (option.back() == ')') {
    size_t open = option.rfind('(');
    if (open != std::string::npos) {
      std::string id = option.substr(open + 1, option.size() - open - 2);
      if (id.find('.') != std::string::npos && id.find(' ') == std::string::npos) return id;
    }
  }
  std::string s = starts_with(option, CHECK) ? option.substr(strlen(CHECK)) : option;
  if (s.find('.') != std::string::npos && s.find(' ') == std::string::npos) return s;
  return "";
}

// "Name (domain.object)" -> "Name"
inline std::string name_from_option(const std::string &option) {
  size_t open = option.rfind(" (");
  if (open == std::string::npos || option.back() != ')') return option;
  return option.substr(0, open);
}

inline std::vector<std::string> split(const std::string &text, char separator) {
  std::vector<std::string> result;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(separator, start);
    if (end == std::string::npos) end = text.size();
    std::string part = text.substr(start, end - start);
    while (!part.empty() && (part.back() == ' ' || part.back() == '\r')) part.pop_back();
    while (!part.empty() && part.front() == ' ') part.erase(0, 1);
    if (!part.empty()) result.push_back(part);
    start = end + 1;
  }
  return result;
}

inline std::string join(const std::vector<std::string> &parts, char separator) {
  std::string s;
  for (const auto &p : parts) {
    if (!s.empty()) s += separator;
    s += p;
  }
  return s;
}

// Motion sensors are stored without the "binary_sensor." prefix (text entities hold max 255 chars)
inline std::vector<std::string> motion_list(const std::string &stored) {
  std::vector<std::string> l = split(stored, ',');
  for (auto &s : l)
    if (s.find('.') == std::string::npos) s = "binary_sensor." + s;
  return l;
}
inline std::string motion_store(const std::vector<std::string> &list) {
  std::vector<std::string> short_ids;
  for (const auto &s : list) short_ids.push_back(starts_with(s, "binary_sensor.") ? s.substr(14) : s);
  return join(short_ids, ',');
}

// ---------------------------------------------------------------------------
// HA state cache: every entity (and attribute) is subscribed to only once
// Key: "domain.object" or "domain.object#attribute"
// ---------------------------------------------------------------------------
inline std::map<std::string, std::string> &states() {
  static std::map<std::string, std::string> m;
  return m;
}
inline std::set<std::string> &subscriptions() {
  static std::set<std::string> s;
  return s;
}
inline std::function<void(const std::string &)> &on_state_change() {
  static std::function<void(const std::string &)> f;
  return f;
}

// Start watching an entity. Returns true for a new subscription
// (a subscription added while connected takes effect after the HA connection is refreshed).
inline bool watch(const std::string &entity, const char *attribute = nullptr) {
  if (entity.empty()) return false;
  std::string key = attribute ? entity + "#" + attribute : entity;
  if (!subscriptions().insert(key).second) return false;
  esphome::optional<std::string> attr;
  if (attribute != nullptr) attr = std::string(attribute);
  esphome::api::global_api_server->subscribe_home_assistant_state(
      entity, attr, std::function<void(const std::string &)>([key](const std::string &s) {
        states()[key] = s;
        if (on_state_change()) on_state_change()(key);
      }));
  return true;
}

inline bool watch_weather(const std::string &weather) {
  bool added = watch(weather);
  for (const char *a : {"temperature", "humidity", "pressure", "wind_speed"}) added |= watch(weather, a);
  return added;
}

inline std::string state(const std::string &key) {
  auto it = states().find(key);
  return it == states().end() ? std::string() : it->second;
}

// Is any entity in the list "on"?
inline bool any_on(const std::vector<std::string> &entities) {
  for (const auto &e : entities)
    if (state(e) == "on") return true;
  return false;
}

// Close the HA connection; HA reconnects within a few seconds, reads the current
// menu options and picks up new subscriptions.
inline void refresh_ha_connection() {
  for (auto &client : esphome::api::global_api_server->active_clients()) client->on_fatal_error();
}

// ---------------------------------------------------------------------------
// Menus (select). Option strings must stay in memory as long as the select lives.
// ---------------------------------------------------------------------------
struct MenuStore {
  std::vector<std::string> texts;  // Option texts (the select keeps pointers into these)
  std::vector<std::string> list;   // Full list received from HA ("Name (id)")
};

inline std::map<esphome::select::Select *, MenuStore *> &menus() {
  static std::map<esphome::select::Select *, MenuStore *> m;
  return m;
}

inline MenuStore *menu(esphome::select::Select *sel) {
  auto &m = menus();
  auto it = m.find(sel);
  if (it == m.end()) it = m.emplace(sel, new MenuStore()).first;
  return it->second;
}

inline void write_options(esphome::select::Select *sel, std::vector<std::string> &&new_texts, size_t selected) {
  MenuStore *d = menu(sel);
  std::vector<std::string> old = std::move(d->texts);
  d->texts = std::move(new_texts);
  esphome::FixedVector<const char *> p;
  p.init(d->texts.size());
  for (const auto &t : d->texts) p.push_back(t.c_str());
  sel->traits.set_options(p);
  sel->publish_state(selected);
  // the old texts are freed here, after the new list is in place
}

// Store the full list received from HA (an empty list keeps the current one)
inline void store_list(esphome::select::Select *sel, const std::vector<std::string> &list) {
  if (!list.empty()) menu(sel)->list = list;
}

// Single-select menu: "— None —" + list. The selected value is the stored option text.
inline void setup_single_menu(esphome::select::Select *sel, const std::string &selected_text) {
  MenuStore *d = menu(sel);
  std::string selected_id = id_from_option(selected_text);
  std::vector<std::string> m;
  m.reserve(d->list.size() + 2);
  m.emplace_back(NONE);
  size_t selected = 0;
  for (const auto &s : d->list) {
    if (!selected_id.empty() && selected == 0 && id_from_option(s) == selected_id) selected = m.size();
    m.push_back(s);
  }
  if (!selected_id.empty() && selected == 0) {  // List not loaded yet, or entity not in the list
    selected = m.size();
    m.push_back(selected_text);
  }
  write_options(sel, std::move(m), selected);
}

// Multi-select menu: first option is a summary ("Selected: 2 sensors"), then the selected
// entities (✓) and the rest. Selecting an option adds/removes it.
inline void setup_multi_menu(esphome::select::Select *sel, const std::vector<std::string> &selected_ids) {
  MenuStore *d = menu(sel);
  std::vector<std::string> m;
  m.reserve(d->list.size() + selected_ids.size() + 1);
  if (selected_ids.empty()) m.push_back("— No sensors selected —");
  else
    m.push_back("Selected: " + std::to_string(selected_ids.size()) + (selected_ids.size() == 1 ? " sensor" : " sensors"));
  std::set<std::string> added;
  for (const auto &id : selected_ids) {  // Selected ones first
    std::string label = id;
    for (const auto &s : d->list)
      if (id_from_option(s) == id) {
        label = s;
        break;
      }
    m.push_back(CHECK + label);
    added.insert(id);
  }
  for (const auto &s : d->list)
    if (added.count(id_from_option(s)) == 0) m.push_back(s);
  write_options(sel, std::move(m), 0);
}

// Add/remove the chosen option in a multi-select; returns the new list
inline std::vector<std::string> toggle_multi(const std::vector<std::string> &selected_ids, const std::string &option) {
  std::vector<std::string> result = selected_ids;
  std::string id = id_from_option(option);
  if (id.empty()) return result;  // Summary row was chosen
  auto it = std::find(result.begin(), result.end(), id);
  if (it != result.end()) result.erase(it);
  else result.push_back(id);
  return result;
}

// ---------------------------------------------------------------------------
// Other helpers
// ---------------------------------------------------------------------------

// "2026-12-08T10:00:00+00:00" -> UNIX time (s). 0 if invalid.
inline time_t iso_time(const std::string &iso) {
  if (iso.size() < 16) return 0;
  int year = atoi(iso.substr(0, 4).c_str());
  int month = atoi(iso.substr(5, 2).c_str());
  int day = atoi(iso.substr(8, 2).c_str());
  int hour = atoi(iso.substr(11, 2).c_str());
  int minute = atoi(iso.substr(14, 2).c_str());
  if (year < 2000 || month < 1 || month > 12) return 0;

  int offset_min = 0;
  size_t p = iso.find_first_of("+-Z", 19);
  if (p != std::string::npos && iso[p] != 'Z' && iso.size() >= p + 6) {
    int sign = iso[p] == '-' ? -1 : 1;
    offset_min = sign * (atoi(iso.substr(p + 1, 2).c_str()) * 60 + atoi(iso.substr(p + 4, 2).c_str()));
  }

  // Days since 1970-01-01 from the civil date
  int y = year - (month <= 2 ? 1 : 0);
  int era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = static_cast<unsigned>(y - era * 400);
  unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int64_t days = static_cast<int64_t>(era) * 146097 + doe - 719468;
  return static_cast<time_t>(days * 86400 + hour * 3600 + minute * 60 - offset_min * 60);
}

// ISO time -> hour (0-23) in the device's time zone. -1 if invalid.
inline int local_hour(const std::string &iso) {
  time_t t = iso_time(iso);
  if (t == 0) return -1;
  return esphome::ESPTime::from_epoch_local(t).hour;
}

// "Tuesday, December 8"
inline std::string format_date(const esphome::ESPTime &t) {
  static const char *const DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  static const char *const MONTHS[] = {"January", "February", "March",     "April",   "May",      "June",
                                       "July",    "August",   "September", "October", "November", "December"};
  if (!t.is_valid() || t.day_of_week < 1 || t.day_of_week > 7 || t.month < 1 || t.month > 12) return "";
  return std::string(DAYS[t.day_of_week - 1]) + ", " + MONTHS[t.month - 1] + " " + std::to_string(t.day_of_month);
}

// HA action to call for the entity assigned to the on-screen button, by domain
inline std::string button_action(const std::string &entity) {
  std::string domain = entity.substr(0, entity.find('.'));
  if (domain == "script") return "script.turn_on";
  if (domain == "scene") return "scene.turn_on";
  if (domain == "button") return "button.press";
  if (domain == "switch") return "switch.toggle";
  if (domain == "light") return "light.toggle";
  if (domain == "lock") return "lock.unlock";
  if (domain == "cover") return "cover.toggle";
  return "homeassistant.toggle";
}

// Weather condition -> coloured MDI icon (LVGL recolor format)
inline const char *weather_icon(const std::string &x) {
  if (x == "sunny") return "#FFC107 \U000F0599#";
  if (x == "clear-night") return "#5C6BC0 \U000F0594#";
  if (x == "partlycloudy") return "#FFE082 \U000F0595#";
  if (x == "cloudy") return "#B0BEC5 \U000F0590#";
  if (x == "fog") return "#90A4AE \U000F0591#";
  if (x == "rainy") return "#29B6F6 \U000F0597#";
  if (x == "pouring") return "#0288D1 \U000F0596#";
  if (x == "lightning" || x == "lightning-rainy") return "#FFA000 \U000F067E#";
  if (x == "snowy" || x == "snowy-rainy") return "#E1F5FE \U000F0598#";
  return "#FFFFFF \U000F14E4#";
}

inline const char *weather_text(const std::string &x) {
  if (x == "sunny") return "Sunny";
  if (x == "clear-night") return "Clear";
  if (x == "partlycloudy") return "Partly Cloudy";
  if (x == "cloudy") return "Cloudy";
  if (x == "fog") return "Fog";
  if (x == "hail") return "Hail";
  if (x == "lightning") return "Lightning";
  if (x == "lightning-rainy") return "Thunderstorm";
  if (x == "pouring") return "Heavy Rain";
  if (x == "rainy") return "Rainy";
  if (x == "snowy") return "Snowy";
  if (x == "snowy-rainy") return "Sleet";
  if (x == "windy" || x == "windy-variant") return "Windy";
  if (x == "exceptional") return "Exceptional";
  return "Weather";
}

}  // namespace door_screen
