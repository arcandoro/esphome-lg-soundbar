#pragma once

#ifdef USE_ESP32

#include <array>
#include <deque>
#include <vector>

#include <esp_gap_bt_api.h>
#include <esp_spp_api.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/stream_buffer.h>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/component.h"

namespace esphome::lg_soundbar_bt {

enum class Control : uint8_t {
  CONNECTION,
  MUTE,
  NIGHT_MODE,
  DRC,
  AUTO_VOLUME,
  AUTO_POWER,
  SURROUND,
  NEURAL_X,
  VOLUME,
  WOOFER,
  CENTER,
  REAR,
  OVERHEAD,
  BASS,
  MIDDLE,
  TREBLE,
  DIALOG,
  AV_SYNC,
  SLEEP,
  INPUT,
  SOUND_MODE,
  POWER_OFF,
};

/// Lo que las funciones de Bluetooth (otra tarea) comunican al bucle principal.
struct Event {
  enum Type : uint8_t { READY, SCN_FOUND, SCN_FAILED, OPENED, OPEN_FAILED, CLOSED, PAIRED, PAIR_FAILED } type;
  uint32_t value;
};

struct Frame {
  uint8_t major;
  uint8_t minor;
  std::vector<uint8_t> payload;
};

/// Un ajuste de nivel de la barra y el margen que ella misma declara.
struct Level {
  uint8_t minor;
  Control control;
  bool is_signed;
  uint8_t scale;  // unidades mostradas por cada paso de la barra
  int minimum;
  int maximum;
};

struct Command {
  Control control;
  int value;
};

class LGSoundbar : public Component {
  SUB_SWITCH(connection)
  SUB_SWITCH(mute)
  SUB_SWITCH(night_mode)
  SUB_SWITCH(drc)
  SUB_SWITCH(auto_volume)
  SUB_SWITCH(auto_power)
  SUB_SWITCH(surround)
  SUB_SWITCH(neural_x)
  SUB_BINARY_SENSOR(subwoofer)
  SUB_BINARY_SENSOR(rear)
  SUB_NUMBER(volume)
  SUB_NUMBER(woofer_level)
  SUB_NUMBER(center_level)
  SUB_NUMBER(rear_level)
  SUB_NUMBER(overhead_level)
  SUB_NUMBER(bass)
  SUB_NUMBER(middle)
  SUB_NUMBER(treble)
  SUB_NUMBER(dialog)
  SUB_NUMBER(av_sync)
  SUB_NUMBER(sleep_timer)
  SUB_SELECT(input)
  SUB_SELECT(sound_mode)

 public:
  void set_address(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e, uint8_t f) {
    this->address_ = {a, b, c, d, e, f};
  }
  void set_status_text(text_sensor::TextSensor *t) { this->status_text_ = t; }
  void set_audio_format_text(text_sensor::TextSensor *t) { this->audio_format_text_ = t; }
  void set_supported_text(text_sensor::TextSensor *t) { this->supported_text_ = t; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  /// Orden llegada desde Home Assistant. Si no hay conexion, conecta primero.
  void request(Control control, int value);

 protected:
  enum class State : uint8_t { OFF, IDLE, WAITING, DISCOVERING, CONNECTING, HANDSHAKE, READY, CLOSING };

  static void gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param);
  static void spp_callback(esp_spp_cb_event_t event, esp_spp_cb_param_t *param);

  bool start_bluetooth_();
  void post_(Event::Type type, uint32_t value = 0);
  void handle_event_(const Event &event);
  void set_state_(State state);
  void connect_();
  void open_channel_();
  void disconnect_();
  void link_lost_(const char *reason);
  void fail_(const char *reason);
  void retry_(const char *reason);
  void ask_missing_();

  void queue_(uint8_t major, uint8_t minor, std::vector<uint8_t> payload = {});
  void parse_();
  void handle_frame_(const Frame &frame);
  void handle_utility_(const Frame &frame);
  void handle_sound_(const std::vector<uint8_t> &p);
  number::Number *number_for_(Control control);
  switch_::Switch *switch_for_(uint8_t minor);
  void publish_tone_();
  void handle_input_(uint8_t input);
  void start_handshake_();
  void query_input_();
  void switch_back_();
  void apply_(const Command &command);
  void status_(const char *text);

  std::array<uint8_t, 6> address_{};
  text_sensor::TextSensor *status_text_{nullptr};
  text_sensor::TextSensor *audio_format_text_{nullptr};
  text_sensor::TextSensor *supported_text_{nullptr};

  QueueHandle_t events_{nullptr};
  StreamBufferHandle_t rx_{nullptr};

  State state_{State::OFF};
  uint32_t state_since_{0};
  uint32_t handle_{0};
  uint8_t scn_{0};        // canal RFCOMM; se recuerda entre conexiones
  bool scn_cached_{false};
  std::vector<uint8_t> buffer_;
  std::deque<std::vector<uint8_t>> tx_;
  uint32_t last_tx_{0};
  std::vector<Command> pending_;
  uint8_t attempts_{0};
  bool retry_after_close_{false};
  uint32_t input_asked_at_{0};
  std::vector<uint8_t> unanswered_;  // ajustes preguntados que la barra aun no ha contestado
  uint8_t ask_rounds_{0};
  uint32_t ask_at_{0};

  int input_{-1};
  int initial_input_{-1};
  bool combined_arc_{true};  // la app trata Optica, ARC y eARC como una sola entrada
  bool flags_known_{false};
  int restore_input_{-1};
  uint8_t restore_tries_{0};
  uint32_t restore_at_{0};
  uint8_t volume_max_{100};
  uint8_t special_eq_{0};
  bool three_band_{false};
  bool tone_known_{false};
  int8_t bass_{0};
  int8_t middle_{0};
  int8_t treble_{0};
  std::array<Level, 6> levels_{{
      {0x1B, Control::WOOFER, true, 1, -15, 6},
      {0x26, Control::CENTER, true, 1, -6, 6},
      {0x21, Control::REAR, true, 1, -6, 6},
      {0x29, Control::OVERHEAD, true, 1, -6, 6},
      {0x2B, Control::DIALOG, true, 1, 0, 6},
      {0x1A, Control::AV_SYNC, false, 10, 0, 30},
  }};
};

class SoundbarSwitch : public switch_::Switch {
 public:
  SoundbarSwitch(LGSoundbar *parent, Control control) : parent_(parent), control_(control) {}

 protected:
  void write_state(bool state) override { this->parent_->request(this->control_, state ? 1 : 0); }
  LGSoundbar *parent_;
  Control control_;
};

class SoundbarNumber : public number::Number {
 public:
  SoundbarNumber(LGSoundbar *parent, Control control) : parent_(parent), control_(control) {}

 protected:
  void control(float value) override { this->parent_->request(this->control_, static_cast<int>(lroundf(value))); }
  LGSoundbar *parent_;
  Control control_;
};

class SoundbarSelect : public select::Select {
 public:
  SoundbarSelect(LGSoundbar *parent, Control control) : parent_(parent), control_(control) {}

 protected:
  void control(size_t index) override { this->parent_->request(this->control_, static_cast<int>(index)); }
  LGSoundbar *parent_;
  Control control_;
};

class SoundbarButton : public button::Button {
 public:
  explicit SoundbarButton(LGSoundbar *parent) : parent_(parent) {}

 protected:
  void press_action() override { this->parent_->request(Control::POWER_OFF, 0); }
  LGSoundbar *parent_;
};

}  // namespace esphome::lg_soundbar_bt

#endif
