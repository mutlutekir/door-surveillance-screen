#include "mjpeg_stream.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"  // espressif/esp_new_jpeg (SIMD-accelerated on the S3)

#include <cstring>

namespace esphome {
namespace mjpeg_stream {

static const char *const TAG = "mjpeg_stream";

void MjpegStream::set_url(const std::string &url) {
  if (this->url_mutex_ == nullptr) {
    // Before setup() (default URL from the YAML)
    this->url_ = url;
    return;
  }
  xSemaphoreTake(this->url_mutex_, portMAX_DELAY);
  bool changed = (url != this->url_);
  this->url_ = url;
  xSemaphoreGive(this->url_mutex_);
  if (changed) {
    ESP_LOGI(TAG, "Stream URL changed, reconnecting");
    this->reconnect_requested_ = true;
  }
}

std::string MjpegStream::get_url() {
  if (this->url_mutex_ == nullptr) return this->url_;
  xSemaphoreTake(this->url_mutex_, portMAX_DELAY);
  std::string copy = this->url_;
  xSemaphoreGive(this->url_mutex_);
  return copy;
}

// Free the PSRAM buffers
MjpegStream::~MjpegStream() {
  if (this->jpeg_buf_ != nullptr) heap_caps_free(this->jpeg_buf_);
  if (this->decode_buf_ != nullptr) heap_caps_free(this->decode_buf_);
}

void MjpegStream::setup() {
  ESP_LOGCONFIG(TAG, "MJPEG Stream:");
  ESP_LOGCONFIG(TAG, "  URL: %s", this->url_.c_str());
  ESP_LOGCONFIG(TAG, "  Size: %dx%d", this->width_, this->height_);

  this->jpeg_buf_ = static_cast<uint8_t *>(
      heap_caps_malloc(this->jpeg_buffer_size_, MALLOC_CAP_SPIRAM));
  // esp_new_jpeg needs a 16-byte aligned output buffer
  this->decode_buf_ = static_cast<uint16_t *>(heap_caps_aligned_alloc(
      16, static_cast<size_t>(this->width_) * this->height_ * 2, MALLOC_CAP_SPIRAM));

  if (this->jpeg_buf_ == nullptr || this->decode_buf_ == nullptr) {
    ESP_LOGE(TAG, "PSRAM allocation failed - not starting stream task");
    this->mark_failed();
    return;
  }

  this->frame_mutex_ = xSemaphoreCreateMutex();
  this->url_mutex_ = xSemaphoreCreateMutex();

  // Low priority (2) so the stream task never starves the UI
  BaseType_t ok = xTaskCreatePinnedToCore(&MjpegStream::stream_task_trampoline, "mjpeg_stream", this->stack_size_,
                                            this, 2 /* priority */, &this->task_handle_, 0 /* core */);
  if (ok != pdPASS) {
    ESP_LOGE(TAG, "Failed to create stream task");
    this->mark_failed();
  }
}

void MjpegStream::loop() {
  if (this->canvas_ == nullptr) return;

  // When the camera page is reopened, don't show the stale frame from the last session
  if (this->clear_canvas_ && !this->new_frame_ready_) {
    void *buf = const_cast<void *>(lv_canvas_get_buf(this->canvas_));
    if (buf != nullptr) {
      memset(buf, 0, static_cast<size_t>(this->width_) * this->height_ * 2);
      lv_obj_invalidate(this->canvas_);
    }
    this->clear_canvas_ = false;
  }

  if (!this->new_frame_ready_) return;
  if (xSemaphoreTake(this->frame_mutex_, 0) != pdTRUE) return;

  void *canvas_buf = const_cast<void *>(lv_canvas_get_buf(this->canvas_));
  if (canvas_buf != nullptr) {
    memcpy(canvas_buf, this->decode_buf_, static_cast<size_t>(this->width_) * this->height_ * 2);
    lv_obj_invalidate(this->canvas_);
  }

  this->new_frame_ready_ = false;
  this->clear_canvas_ = false;  // A new frame was drawn, no need to clear
  xSemaphoreGive(this->frame_mutex_);
}

void MjpegStream::stream_task_trampoline(void *param) {
  static_cast<MjpegStream *>(param)->stream_task_();
}

void MjpegStream::stream_task_() {
  uint32_t backoff_ms = 1000;
  const uint32_t max_backoff_ms = 15000;

  while (true) {
    std::string url = this->get_url();
    if (url.empty()) {
      vTaskDelay(pdMS_TO_TICKS(1000));  // No URL set yet, wait
      continue;
    }

    this->reconnect_requested_ = false;
    ESP_LOGI(TAG, "Connecting to %s", url.c_str());
    uint32_t started = millis();
    this->run_connection_(url);

    if (this->reconnect_requested_) {
      backoff_ms = 1000;
      continue;  // URL changed, connect to the new one right away
    }
    // Reset the backoff if the connection was healthy for a while
    if (millis() - started > 30000) backoff_ms = 1000;

    ESP_LOGW(TAG, "Stream disconnected, retrying in %lu ms", (unsigned long) backoff_ms);
    vTaskDelay(pdMS_TO_TICKS(backoff_ms));
    backoff_ms = std::min(backoff_ms * 2, max_backoff_ms);
  }
}

void MjpegStream::run_connection_(const std::string &url) {
  esp_http_client_config_t config = {};
  config.url = url.c_str();
  config.timeout_ms = 3000;
  config.keep_alive_enable = true;
  config.buffer_size = 4096;

  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (client == nullptr) return;

  esp_err_t err = esp_http_client_open(client, 0);
  if (err != ESP_OK) {
    esp_http_client_cleanup(client);
    return;
  }

  esp_http_client_fetch_headers(client);
  int status = esp_http_client_get_status_code(client);

  if (status != 200) {
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return;
  }

  this->chunk_len_ = 0;
  this->chunk_pos_ = 0;

  while (esp_http_client_is_complete_data_received(client) == false) {
    if (this->reconnect_requested_) break;  // URL changed

    // SWEEP: while the screen is off, KEEP the connection and discard incoming data.
    // No stale frames pile up in the TCP queue and the stream is ready the moment
    // the screen turns on.
    if (!this->stream_active_) {
      this->chunk_pos_ = this->chunk_len_ = 0;
      int r = esp_http_client_read(client, reinterpret_cast<char *>(this->chunk_), sizeof(this->chunk_));
      if (r <= 0) break;  // Server really went away: reconnect from scratch

      vTaskDelay(pdMS_TO_TICKS(1));
      continue;
    }

    // Screen is on: read the next frame
    uint32_t read_start = millis();
    size_t frame_len = this->read_one_frame_(client);
    if (frame_len == 0) break;

    uint32_t read_time = millis() - read_start;

    // Stale frame filter: go2rtc sends ~4 frames/s (~250 ms apart).
    // A frame read almost instantly (<30 ms) was already waiting in the TCP queue,
    // so a newer one is behind it -> skip it and draw the newest.
    // Right after the screen turns on, draw the first frame without waiting.
    bool forced = this->force_next_frame_;
    if (!forced && read_time < 30) {
      continue;
    }
    if (this->new_frame_ready_) {
      continue;  // The previous frame hasn't been drawn yet
    }
    this->force_next_frame_ = false;

    // Fresh frame: decode it and hand it to the display
    if (xSemaphoreTake(this->frame_mutex_, pdMS_TO_TICKS(200)) == pdTRUE) {
      if (this->decode_jpeg_(frame_len)) {
        this->new_frame_ready_ = true;
        this->frame_count_++;
        this->last_frame_ms_ = millis();
      } else {
        this->error_count_++;
      }
      xSemaphoreGive(this->frame_mutex_);
    }
  }

  esp_http_client_close(client);
  esp_http_client_cleanup(client);
}

size_t MjpegStream::read_one_frame_(esp_http_client_handle_t client) {
  size_t len = 0;
  bool found_soi = false;
  uint8_t prev_byte = 0;

  while (true) {
    // Nothing left over from the previous read: read a new chunk
    if (this->chunk_pos_ >= this->chunk_len_) {
      int r = esp_http_client_read(client, reinterpret_cast<char *>(this->chunk_), sizeof(this->chunk_));
      if (r <= 0) {
        this->chunk_pos_ = this->chunk_len_ = 0;
        return 0;
      }
      this->chunk_len_ = r;
      this->chunk_pos_ = 0;
    }

    while (this->chunk_pos_ < this->chunk_len_) {
      uint8_t byte = this->chunk_[this->chunk_pos_++];

      if (!found_soi) {
        if (prev_byte == 0xFF && byte == 0xD8) {
          this->jpeg_buf_[0] = 0xFF;
          this->jpeg_buf_[1] = 0xD8;
          len = 2;
          found_soi = true;
        }
        prev_byte = byte;
        continue;
      }

      if (len >= this->jpeg_buffer_size_) {
        // Frame doesn't fit the buffer: drop it and look for the next SOI (keep the connection)
        ESP_LOGW(TAG, "Frame larger than jpeg_buffer_size, skipping");
        found_soi = false;
        len = 0;
        prev_byte = byte;
        continue;
      }

      this->jpeg_buf_[len++] = byte;

      // End of frame; the remaining bytes stay in chunk_ for the next frame
      if (len >= 4 && this->jpeg_buf_[len - 2] == 0xFF && this->jpeg_buf_[len - 1] == 0xD9) {
        return len;
      }
      prev_byte = byte;
    }
  }
}

bool MjpegStream::decode_jpeg_(size_t jpeg_len) {
  jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
  config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;  // Same as the LVGL canvas (native uint16 RGB565)

  jpeg_dec_handle_t dec = nullptr;
  if (jpeg_dec_open(&config, &dec) != JPEG_ERR_OK) return false;

  bool ok = false;
  jpeg_dec_io_t io{};
  jpeg_dec_header_info_t info{};
  io.inbuf = this->jpeg_buf_;
  io.inbuf_len = static_cast<int>(jpeg_len);

  do {
    if (jpeg_dec_parse_header(dec, &io, &info) != JPEG_ERR_OK) break;

    // Wrong size: don't draw, to avoid overflowing the buffer (go2rtc must send 480x480)
    if (info.width != this->width_ || info.height != this->height_) {
      ESP_LOGW(TAG, "Unexpected frame size %ux%u (expected %dx%d)", info.width, info.height, this->width_,
               this->height_);
      break;
    }

    int out_len = 0;
    if (jpeg_dec_get_outbuf_len(dec, &out_len) != JPEG_ERR_OK ||
        out_len > this->width_ * this->height_ * 2) {
      break;
    }

    io.outbuf = reinterpret_cast<uint8_t *>(this->decode_buf_);
    if (jpeg_dec_process(dec, &io) != JPEG_ERR_OK) break;

    ok = true;
  } while (false);

  jpeg_dec_close(dec);
  return ok;
}

}  // namespace mjpeg_stream
}  // namespace esphome
