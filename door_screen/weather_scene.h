#pragma once
// Door Surveillance Screen - animated weather scene
// The sky colour follows the weather condition; clouds drift in two layers at
// different speeds; rain, snow, rotating sun rays, twinkling stars, fog, wind
// and lightning effects. A single LVGL timer (20 fps) runs only while the
// weather page is visible, so it never slows down the camera stream.

#include "esphome.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace door_screen {

class WeatherScene {
 public:
  static constexpr int WIDTH = 480;
  static constexpr int HEIGHT = 480;
  static constexpr int CLOUDS = 3;
  static constexpr int DROPS = 40;
  static constexpr int FLAKES = 30;
  static constexpr int STARS = 24;
  static constexpr int RAYS = 12;
  static constexpr int FOG_BANDS = 3;
  static constexpr int WIND_STREAKS = 8;

  // container: the first (bottom-most) full-screen object of the page
  void setup(lv_obj_t *container) {
    if (this->container_ != nullptr) return;
    this->container_ = container;
    lv_obj_remove_flag(container, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(container, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scrollbar_mode(container, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_opa(container, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad_dir(container, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(container, 0, 0);
    lv_obj_set_style_radius(container, 0, 0);
    lv_obj_set_style_pad_all(container, 0, 0);

    // Sun: glow, body and rotating ray dots
    this->glow_ = this->circle_(container, 150, 0xFFC107, LV_OPA_30);
    for (auto &r : this->rays_) r = this->circle_(container, 10, 0xFFD54F, LV_OPA_80);
    this->sun_ = this->circle_(container, 96, 0xFFC107, LV_OPA_COVER);

    // Night: stars and a crescent moon (moon + a sky-coloured covering circle)
    for (auto &s : this->stars_) {
      s.o = this->circle_(container, 3, 0xFFFFFF, LV_OPA_COVER);
      s.x = random_(10, WIDTH - 10);
      s.y = random_(20, 290);
      s.phase = random_(0, 628) / 100.0f;
      s.speed = random_(4, 12) / 100.0f;
      lv_obj_set_pos(s.o, (int) s.x, (int) s.y);
    }
    this->moon_ = this->circle_(container, 66, 0xE8EAF6, LV_OPA_COVER);
    this->moon_cover_ = this->circle_(container, 66, 0x0B1530, LV_OPA_COVER);

    // Fog bands
    for (int i = 0; i < FOG_BANDS; i++) {
      this->fog_[i] = this->object_(container, 640, 26, 0xFFFFFF, LV_OPA_20, LV_RADIUS_CIRCLE);
    }

    // Clouds (back to front)
    for (auto &c : this->clouds_) c.o = this->cloud_(container, 170, &c.parts[0]);

    // Wind streaks, rain, snow
    for (auto &w : this->wind_) w.o = this->object_(container, random_(30, 70), 2, 0xFFFFFF, LV_OPA_40, 1);
    for (auto &d : this->drops_) d.o = this->object_(container, 2, 16, 0xA0C8FF, LV_OPA_70, 1);
    for (auto &f : this->flakes_) {
      int size = random_(3, 7);
      f.o = this->circle_(container, size, 0xFFFFFF, LV_OPA_90);
    }

    // Lightning flash (full screen)
    this->flash_ = this->object_(container, WIDTH, HEIGHT, 0xFFFFFF, LV_OPA_TRANSP, 0);

    this->timer_ = lv_timer_create(&WeatherScene::timer_cb_, 50, this);
    lv_timer_pause(this->timer_);
    this->set_condition("", false);
  }

  // HA weather condition (sunny, rainy, ...) and whether the sun is down
  void set_condition(const std::string &condition, bool night) {
    if (this->container_ == nullptr) return;
    Kind k = EMPTY;
    if (condition == "sunny") k = night ? NIGHT : SUNNY;
    else if (condition == "clear-night") k = NIGHT;
    else if (condition == "partlycloudy") k = night ? PARTLY_NIGHT : PARTLY;
    else if (condition == "cloudy") k = CLOUDY;
    else if (condition == "fog") k = FOG;
    else if (condition == "rainy" || condition == "hail") k = RAIN;
    else if (condition == "pouring") k = POURING;
    else if (condition == "lightning" || condition == "lightning-rainy") k = STORM;
    else if (condition == "snowy") k = SNOW;
    else if (condition == "snowy-rainy") k = SLEET;
    else if (condition == "windy" || condition == "windy-variant") k = WINDY;
    else if (condition == "exceptional") k = CLOUDY;
    if (k == this->kind_ && this->night_ == night && this->ready_) return;
    this->kind_ = k;
    this->night_ = night;
    this->ready_ = true;
    this->build_scene_();
  }

  void start() {
    if (this->timer_ != nullptr) lv_timer_resume(this->timer_);
  }
  void stop() {
    if (this->timer_ != nullptr) lv_timer_pause(this->timer_);
    if (this->flash_ != nullptr) lv_obj_set_style_bg_opa(this->flash_, LV_OPA_TRANSP, 0);
  }

 private:
  enum Kind { EMPTY, SUNNY, NIGHT, PARTLY, PARTLY_NIGHT, CLOUDY, FOG, RAIN, POURING, STORM, SNOW, SLEET, WINDY };

  struct Particle {
    lv_obj_t *o{nullptr};
    float x{0}, y{0}, speed{0}, phase{0};
  };
  struct Cloud {
    lv_obj_t *o{nullptr};
    lv_obj_t *parts[3]{};
    float x{0}, speed{0};
    int y{0}, width{170};
  };

  static int random_(int a, int b) { return a + (int) (esp_random() % (uint32_t) (b - a + 1)); }

  lv_obj_t *object_(lv_obj_t *parent, int w, int h, uint32_t color, lv_opa_t opa, int radius) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    return o;
  }
  lv_obj_t *circle_(lv_obj_t *parent, int diameter, uint32_t color, lv_opa_t opa) {
    return this->object_(parent, diameter, diameter, color, opa, LV_RADIUS_CIRCLE);
  }

  // Cloud: a body plus two round puffs. Parts are opaque (no seams where they overlap).
  lv_obj_t *cloud_(lv_obj_t *parent, int width, lv_obj_t **parts) {
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) {
      lv_obj_t *p = lv_obj_create(c);
      lv_obj_remove_style_all(p);
      lv_obj_remove_flag(p, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
      lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
      parts[i] = p;
    }
    this->size_cloud_(c, parts, width);
    return c;
  }
  void size_cloud_(lv_obj_t *c, lv_obj_t **p, int width) {
    int body = width * 30 / 100;
    int d1 = width * 46 / 100, d2 = width * 34 / 100;
    int top = d1 / 2;
    lv_obj_set_size(c, width, top + body);
    lv_obj_set_pos(p[1], width * 14 / 100, 0);
    lv_obj_set_size(p[1], d1, d1);
    lv_obj_set_pos(p[2], width * 50 / 100, top - d2 / 2 + 2);
    lv_obj_set_size(p[2], d2, d2);
    lv_obj_set_pos(p[0], 0, top);
    lv_obj_set_size(p[0], width, body);
  }
  void cloud_color_(Cloud &c, uint32_t color) {
    for (auto *p : c.parts) lv_obj_set_style_bg_color(p, lv_color_hex(color), 0);
  }

  static void show_(lv_obj_t *o, bool visible) {
    if (visible) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  }

  void sky_(uint32_t top, uint32_t bottom) {
    lv_obj_set_style_bg_color(this->container_, lv_color_hex(top), 0);
    lv_obj_set_style_bg_grad_color(this->container_, lv_color_hex(bottom), 0);
    this->sky_top_ = top;
    this->sky_bottom_ = bottom;
  }

  // Sky gradient colour at a given height
  uint32_t sky_color_(int y) const {
    int k = std::max(0, std::min(255, y * 255 / HEIGHT));
    uint32_t r = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
      int a = (this->sky_top_ >> shift) & 0xFF, b = (this->sky_bottom_ >> shift) & 0xFF;
      r |= (uint32_t) (a + (b - a) * k / 255) << shift;
    }
    return r;
  }

  void build_scene_() {
    Kind k = this->kind_;
    bool night = this->night_;

    // Sky colours (top -> bottom)
    switch (k) {
      case SUNNY: this->sky_(0x2F80D1, 0x8CC8F5); break;
      case NIGHT: this->sky_(0x070D1E, 0x1D2B4F); break;
      case PARTLY: this->sky_(0x3A78B8, 0x9CC3E0); break;
      case PARTLY_NIGHT: this->sky_(0x0B1328, 0x283857); break;
      case CLOUDY: night ? this->sky_(0x161D2A, 0x3A4556) : this->sky_(0x4B5B6E, 0x8797A8); break;
      case FOG: night ? this->sky_(0x232A33, 0x4F5965) : this->sky_(0x6B7785, 0xA9B3BD); break;
      case RAIN: this->sky_(0x24364D, 0x4A6077); break;
      case POURING: this->sky_(0x1B2A3D, 0x3B4E64); break;
      case STORM: this->sky_(0x1A1D2B, 0x3C4258); break;
      case SNOW:
      case SLEET: this->sky_(0x5B6B80, 0x9AA9BB); break;
      case WINDY: night ? this->sky_(0x101A2C, 0x34465E) : this->sky_(0x41607E, 0x86A3BD); break;
      default: this->sky_(0x0B192C, 0x3A506B); break;
    }

    // Sun
    bool sun = k == SUNNY || k == PARTLY;
    this->sun_x_ = k == PARTLY ? 205 : 240;
    this->sun_y_ = k == PARTLY ? 195 : 215;
    show_(this->sun_, sun);
    show_(this->glow_, sun);
    for (auto *r : this->rays_) show_(r, sun);
    if (sun) {
      lv_obj_set_pos(this->sun_, this->sun_x_ - 48, this->sun_y_ - 48);
      lv_obj_set_pos(this->glow_, this->sun_x_ - 75, this->sun_y_ - 75);
      this->place_rays_();
    }

    // Moon and stars
    bool moon = k == NIGHT || k == PARTLY_NIGHT;
    show_(this->moon_, moon);
    show_(this->moon_cover_, moon);
    if (moon) {
      int mx = k == PARTLY_NIGHT ? 190 : 225, my = k == PARTLY_NIGHT ? 160 : 180;
      lv_obj_set_pos(this->moon_, mx, my);
      lv_obj_set_pos(this->moon_cover_, mx + 20, my - 12);
      lv_obj_set_style_bg_color(this->moon_cover_, lv_color_hex(this->sky_color_(my + 21)), 0);
    }
    int star_count = k == NIGHT ? STARS : (k == PARTLY_NIGHT ? STARS / 2 : 0);
    for (int i = 0; i < STARS; i++) show_(this->stars_[i].o, i < star_count);

    // Clouds: count, colour (far/near), size and speed
    int clouds = 0;
    uint32_t far = 0xDDE4EC, near = 0xFFFFFF;
    float speed = 0.5f;
    switch (k) {
      case SUNNY: clouds = 1; speed = 0.35f; break;
      case PARTLY: clouds = 2; speed = 0.45f; break;
      case PARTLY_NIGHT: clouds = 2; far = 0x55617A; near = 0x6C7890; speed = 0.4f; break;
      case CLOUDY: clouds = 3; far = night ? 0x4A5466 : 0xAEB8C4; near = night ? 0x606B7E : 0xD4DBE3; break;
      case FOG: clouds = 1; far = 0xC5CCD4; near = 0xC5CCD4; speed = 0.3f; break;
      case RAIN: clouds = 2; far = 0x7D8A9A; near = 0x9AA6B4; break;
      case POURING: clouds = 3; far = 0x5D6979; near = 0x748191; speed = 0.7f; break;
      case STORM: clouds = 3; far = 0x454C5C; near = 0x5B6374; speed = 0.8f; break;
      case SNOW:
      case SLEET: clouds = 2; far = 0xB8C2CE; near = 0xD6DDE5; speed = 0.4f; break;
      case WINDY: clouds = 2; far = 0xC9D2DC; near = 0xEEF2F6; speed = 1.6f; break;
      default: break;
    }
    static const int ROW_Y[CLOUDS] = {118, 170, 222};
    static const int ROW_WIDTH[CLOUDS] = {150, 190, 130};
    for (int i = 0; i < CLOUDS; i++) {
      Cloud &c = this->clouds_[i];
      bool visible = i < clouds;
      show_(c.o, visible);
      if (!visible) continue;
      int row = clouds == 1 ? 1 : i;  // A single cloud goes in the middle
      c.width = ROW_WIDTH[row];
      c.y = ROW_Y[row];
      this->size_cloud_(c.o, c.parts, c.width);
      this->cloud_color_(c, (i % 2 == 0) ? far : near);
      c.speed = speed * ((i % 2 == 0) ? 0.6f : 1.0f);  // Far clouds move slower: depth
      c.x = random_(-c.width / 2, WIDTH - c.width / 2);
      lv_obj_set_pos(c.o, (int) c.x, c.y);
    }

    // Rain
    int drops = 0;
    float drop_speed = 18;
    if (k == RAIN) drops = 28;
    else if (k == POURING) { drops = DROPS; drop_speed = 26; }
    else if (k == STORM) { drops = 32; drop_speed = 24; }
    else if (k == SLEET) drops = 14;
    for (int i = 0; i < DROPS; i++) {
      Particle &d = this->drops_[i];
      show_(d.o, i < drops);
      d.x = random_(0, WIDTH);
      d.y = random_(-HEIGHT, HEIGHT);
      d.speed = drop_speed + random_(-4, 4);
      lv_obj_set_style_bg_color(d.o, lv_color_hex(k == SLEET ? 0xD6E6FF : 0xA0C8FF), 0);
    }

    // Snow
    int flakes = k == SNOW ? FLAKES : (k == SLEET ? FLAKES / 2 : 0);
    for (int i = 0; i < FLAKES; i++) {
      Particle &f = this->flakes_[i];
      show_(f.o, i < flakes);
      f.x = random_(0, WIDTH);
      f.y = random_(-HEIGHT, HEIGHT);
      f.speed = random_(12, 30) / 10.0f;
      f.phase = random_(0, 628) / 100.0f;
    }

    // Fog
    for (int i = 0; i < FOG_BANDS; i++) {
      show_(this->fog_[i], k == FOG);
      lv_obj_set_y(this->fog_[i], 175 + i * 42);
    }

    // Wind
    for (auto &w : this->wind_) {
      show_(w.o, k == WINDY);
      w.x = random_(-WIDTH, WIDTH);
      w.y = random_(110, 290);
      w.speed = random_(14, 24);
    }

    this->flash_counter_ = random_(40, 100);
    lv_obj_set_style_bg_opa(this->flash_, LV_OPA_TRANSP, 0);
    show_(this->flash_, k == STORM);
  }

  void place_rays_() {
    for (int i = 0; i < RAYS; i++) {
      float a = this->angle_ + i * (6.2831853f / RAYS);
      lv_obj_set_pos(this->rays_[i], this->sun_x_ + (int) (78 * cosf(a)) - 5, this->sun_y_ + (int) (78 * sinf(a)) - 5);
    }
  }

  static void timer_cb_(lv_timer_t *t) { static_cast<WeatherScene *>(lv_timer_get_user_data(t))->frame_(); }

  void frame_() {
    this->frame_count_++;
    Kind k = this->kind_;

    if (k == SUNNY || k == PARTLY) {
      this->angle_ += 0.012f;
      this->place_rays_();
      if (this->frame_count_ % 3 == 0) {  // The glow slowly "breathes"
        int opa = 55 + (int) (30 * sinf(this->frame_count_ * 0.03f));
        lv_obj_set_style_bg_opa(this->glow_, (lv_opa_t) opa, 0);
      }
    }

    if ((k == NIGHT || k == PARTLY_NIGHT) && this->frame_count_ % 2 == 0) {
      int n = k == NIGHT ? STARS : STARS / 2;
      for (int i = 0; i < n; i++) {
        Particle &s = this->stars_[i];
        float v = 0.5f + 0.5f * sinf(s.phase + this->frame_count_ * s.speed);
        lv_obj_set_style_bg_opa(s.o, (lv_opa_t) (50 + 205 * v), 0);
      }
    }

    for (auto &c : this->clouds_) {
      if (lv_obj_has_flag(c.o, LV_OBJ_FLAG_HIDDEN)) continue;
      c.x += c.speed;
      if (c.x > WIDTH) c.x = -c.width - random_(0, 80);
      lv_obj_set_x(c.o, (int) c.x);
    }

    for (auto &d : this->drops_) {
      if (lv_obj_has_flag(d.o, LV_OBJ_FLAG_HIDDEN)) continue;
      d.y += d.speed;
      if (d.y > HEIGHT) {
        d.y = -random_(16, 120);
        d.x = random_(0, WIDTH);
      }
      lv_obj_set_pos(d.o, (int) d.x, (int) d.y);
    }

    for (auto &f : this->flakes_) {
      if (lv_obj_has_flag(f.o, LV_OBJ_FLAG_HIDDEN)) continue;
      f.y += f.speed;
      if (f.y > HEIGHT) {
        f.y = -random_(8, 80);
        f.x = random_(0, WIDTH);
      }
      lv_obj_set_pos(f.o, (int) (f.x + 12 * sinf(f.phase + f.y / 45.0f)), (int) f.y);
    }

    if (k == FOG) {
      for (int i = 0; i < FOG_BANDS; i++)
        lv_obj_set_x(this->fog_[i], -80 + (int) (60 * sinf(this->frame_count_ * 0.015f + i * 2.1f)));
    }

    if (k == WINDY) {
      for (auto &w : this->wind_) {
        w.x += w.speed;
        if (w.x > WIDTH) {
          w.x = -random_(80, 400);
          w.y = random_(110, 290);
        }
        lv_obj_set_pos(w.o, (int) w.x, (int) w.y);
      }
    }

    if (k == STORM) {
      // Double flash: bright, off, bright again
      if (--this->flash_counter_ <= 0) {
        int step = -this->flash_counter_;
        static const lv_opa_t PATTERN[] = {200, 0, 0, 150, 60, 0};
        if (step < (int) sizeof(PATTERN)) {
          lv_obj_set_style_bg_opa(this->flash_, PATTERN[step], 0);
        } else {
          this->flash_counter_ = random_(60, 140);
        }
      }
    }
  }

  lv_obj_t *container_{nullptr};
  lv_timer_t *timer_{nullptr};
  Kind kind_{EMPTY};
  bool night_{false};
  bool ready_{false};
  uint32_t frame_count_{0};
  uint32_t sky_top_{0};
  uint32_t sky_bottom_{0};

  lv_obj_t *sun_{nullptr}, *glow_{nullptr};
  lv_obj_t *rays_[RAYS]{};
  int sun_x_{240}, sun_y_{215};
  float angle_{0};

  lv_obj_t *moon_{nullptr}, *moon_cover_{nullptr};
  Particle stars_[STARS];
  Cloud clouds_[CLOUDS];
  Particle drops_[DROPS];
  Particle flakes_[FLAKES];
  lv_obj_t *fog_[FOG_BANDS]{};
  Particle wind_[WIND_STREAKS];
  lv_obj_t *flash_{nullptr};
  int flash_counter_{0};
};

inline WeatherScene &scene() {
  static WeatherScene s;
  return s;
}

// ---------------------------------------------------------------------------
// Forecast curve: line points and dot markers from the temperatures
// ---------------------------------------------------------------------------
inline void update_curve(lv_obj_t *line, lv_obj_t *const *dots, const float *temperatures, int n, int column_width,
                         int top, int height) {
  static lv_point_precise_t p[8];
  if (n < 1) {
    lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 6; i++) lv_obj_add_flag(dots[i], LV_OBJ_FLAG_HIDDEN);
    return;
  }
  float mn = temperatures[0], mx = temperatures[0];
  for (int i = 1; i < n; i++) {
    mn = std::min(mn, temperatures[i]);
    mx = std::max(mx, temperatures[i]);
  }
  float range = std::max(mx - mn, 2.0f);
  float mid = (mx + mn) / 2;
  for (int i = 0; i < n; i++) {
    p[i].x = column_width / 2 + i * column_width;
    p[i].y = top + height / 2 - (temperatures[i] - mid) / range * height;
  }
  lv_line_set_points(line, p, n);
  lv_obj_remove_flag(line, LV_OBJ_FLAG_HIDDEN);
  for (int i = 0; i < 6; i++) {
    if (i < n) {
      lv_obj_set_pos(dots[i], (int) p[i].x - 5, (int) p[i].y - 5);
      lv_obj_remove_flag(dots[i], LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(dots[i], LV_OBJ_FLAG_HIDDEN);
    }
  }
}

}  // namespace door_screen
