#include "lg_soundbar_bt.h"

#ifdef USE_ESP32

#include <algorithm>
#include <cinttypes>
#include <cstring>

#include <esp_bt.h>
#include <esp_bt_main.h>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

// Protocolo segun https://github.com/jeverley/lg-soundbar-bluetooth (docs/protocol.md)
// Trama: 41 54 | mayor | menor | longitud | datos | suma
// Nunca se envian ordenes de firmware (0c/02..06) ni de restablecer ajustes (0d/1f).

namespace esphome::lg_soundbar_bt {

static const char *const TAG = "lg_soundbar_bt";

static constexpr uint8_t GENERAL = 0x00;
static constexpr uint8_t UTILITY = 0x0D;
static constexpr uint8_t IN_BLUETOOTH = 0x07;
static constexpr uint8_t IN_COMBINED_ARC = 0xDF;

static constexpr uint32_t TX_INTERVAL = 50;
static constexpr uint32_t CONNECT_TIMEOUT = 25000;
static constexpr uint32_t HANDSHAKE_TIMEOUT = 6000;
static constexpr uint32_t INPUT_INTERVAL = 700;
static constexpr uint32_t CLOSE_TIMEOUT = 5000;
static constexpr uint32_t RESTORE_WAIT = 3000;
static constexpr uint32_t SETTLE_TIME = 1500;
static constexpr uint32_t RETRY_DELAY = 2000;
static constexpr uint32_t ASK_INTERVAL = 2500;
static constexpr uint8_t MAX_ATTEMPTS = 3;
static constexpr uint8_t MAX_ASK_ROUNDS = 4;
static constexpr uint16_t PAGE_TIMEOUT = 16000;  // 10 s, en pasos de 0,625 ms

// Mismo orden que las listas de __init__.py
static constexpr uint8_t INPUTS[] = {0xDF, 0xC0, 0x07, 0x40};
static constexpr uint8_t MODES[] = {0x90, 0x02, 0x55, 0x97, 0x92, 0x38, 0x54, 0x37};
static const char *const MODE_NAMES[] = {"AI Sound Pro", "Standard", "Cinema", "Clear Voice Pro",
                                         "Sports",       "Music",    "Game",   "Bass Blast"};

// 00/0b: "en que entrada estas". Va sola y nada mas abrir, antes de que la barra salte a Bluetooth.
static uint8_t ask_input[] = {0x41, 0x54, 0x00, 0x0B, 0x00, 0x00};

static LGSoundbar *instance = nullptr;  // NOLINT

static std::string hex_text(const std::vector<uint8_t> &data) {
  static const char *const DIGITS = "0123456789ABCDEF";
  std::string text;
  for (uint8_t b : data) {
    if (!text.empty())
      text += ' ';
    text += DIGITS[b >> 4];
    text += DIGITS[b & 0x0F];
  }
  return text;
}

static bool is_arc(int input) { return input == 0xC3 || input == 0xC4 || input == 0xD0 || input == 0xD1 || input == 0xDF; }
static bool same_input(int a, int b) { return a == b || (is_arc(a) && is_arc(b)); }

void LGSoundbar::dump_config() {
  ESP_LOGCONFIG(TAG, "Barra LG por Bluetooth: %02X:%02X:%02X:%02X:%02X:%02X", this->address_[0], this->address_[1],
                this->address_[2], this->address_[3], this->address_[4], this->address_[5]);
}

void LGSoundbar::setup() {
  instance = this;
  this->events_ = xQueueCreate(16, sizeof(Event));
  this->rx_ = xStreamBufferCreate(2048, 1);
  if (this->events_ == nullptr || this->rx_ == nullptr || !this->start_bluetooth_()) {
    this->status_("Error al arrancar el Bluetooth");
    this->mark_failed();
    return;
  }
  if (this->connection_switch_ != nullptr)
    this->connection_switch_->publish_state(false);
  this->status_("Arrancando");
}

bool LGSoundbar::start_bluetooth_() {
  auto ok = [](esp_err_t err, const char *what) {
    if (err != ESP_OK)
      ESP_LOGE(TAG, "%s: %s", what, esp_err_to_name(err));
    return err == ESP_OK;
  };
  esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
  esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
  if (!ok(esp_bt_controller_init(&cfg), "controller_init") ||
      !ok(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT), "controller_enable") ||
      !ok(esp_bredr_tx_power_set(ESP_PWR_LVL_P3, ESP_PWR_LVL_P9), "tx_power") ||
      !ok(esp_bluedroid_init(), "bluedroid_init") || !ok(esp_bluedroid_enable(), "bluedroid_enable") ||
      !ok(esp_bt_gap_register_callback(gap_callback), "gap_callback") ||
      !ok(esp_spp_register_callback(spp_callback), "spp_callback"))
    return false;
  esp_bt_gap_set_page_timeout(PAGE_TIMEOUT);
  esp_bt_gap_set_device_name("ESP32 Barra LG");
  // Sin pantalla ni teclado: emparejamiento sin codigo.
  esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;
  esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(iocap));
  esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
  esp_spp_cfg_t spp = {};
  spp.mode = ESP_SPP_MODE_CB;
  spp.enable_l2cap_ertm = true;
  spp.tx_buffer_size = 0;
  return ok(esp_spp_enhanced_init(&spp), "spp_init");
}

// ---------- Funciones llamadas desde la tarea de Bluetooth ----------

void LGSoundbar::post_(Event::Type type, uint32_t value) {
  Event event{type, value};
  xQueueSend(this->events_, &event, 0);
}

void LGSoundbar::gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
  auto ours = [](const uint8_t *bda) { return memcmp(bda, instance->address_.data(), 6) == 0; };
  switch (event) {
    case ESP_BT_GAP_AUTH_CMPL_EVT:
      if (ours(param->auth_cmpl.bda)) {
        instance->post_(param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS ? Event::PAIRED : Event::PAIR_FAILED,
                        param->auth_cmpl.stat);
      }
      break;
    case ESP_BT_GAP_CFM_REQ_EVT:
      esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, ours(param->cfm_req.bda));
      break;
    case ESP_BT_GAP_PIN_REQ_EVT: {
      esp_bt_pin_code_t pin = {'0', '0', '0', '0'};
      esp_bt_gap_pin_reply(param->pin_req.bda, ours(param->pin_req.bda), 4, pin);
      break;
    }
    default:
      break;
  }
}

void LGSoundbar::spp_callback(esp_spp_cb_event_t event, esp_spp_cb_param_t *param) {
  switch (event) {
    case ESP_SPP_INIT_EVT:
      if (param->init.status == ESP_SPP_SUCCESS)
        instance->post_(Event::READY);
      break;
    case ESP_SPP_DISCOVERY_COMP_EVT:
      if (param->disc_comp.status == ESP_SPP_SUCCESS && param->disc_comp.scn_num > 0) {
        instance->post_(Event::SCN_FOUND, param->disc_comp.scn[0]);
      } else {
        instance->post_(Event::SCN_FAILED, param->disc_comp.status);
      }
      break;
    case ESP_SPP_OPEN_EVT:
      if (param->open.status == ESP_SPP_SUCCESS) {
        esp_spp_write(param->open.handle, sizeof(ask_input), ask_input);
        instance->post_(Event::OPENED, param->open.handle);
      } else {
        instance->post_(Event::OPEN_FAILED, param->open.status);
      }
      break;
    case ESP_SPP_CLOSE_EVT:
      // Si no llega a abrirse, Bluedroid avisa solo con este evento.
      instance->post_(Event::CLOSED, param->close.status);
      break;
    case ESP_SPP_DATA_IND_EVT:
      xStreamBufferSend(instance->rx_, param->data_ind.data, param->data_ind.len, 0);
      break;
    default:
      break;
  }
}

// ---------- Bucle principal ----------

void LGSoundbar::status_(const char *text) {
  ESP_LOGI(TAG, "%s", text);
  if (this->status_text_ != nullptr)
    this->status_text_->publish_state(text);
}

void LGSoundbar::set_state_(State state) {
  this->state_ = state;
  this->state_since_ = millis();
}

void LGSoundbar::loop() {
  Event event;
  while (xQueueReceive(this->events_, &event, 0) == pdTRUE)
    this->handle_event_(event);

  uint8_t chunk[128];
  size_t got;
  while ((got = xStreamBufferReceive(this->rx_, chunk, sizeof(chunk), 0)) > 0) {
    if (this->state_ == State::HANDSHAKE || this->state_ == State::READY)
      this->buffer_.insert(this->buffer_.end(), chunk, chunk + got);
  }
  this->parse_();

  const uint32_t now = millis();
  if (!this->tx_.empty() && this->handle_ != 0 && now - this->last_tx_ >= TX_INTERVAL) {
    auto &data = this->tx_.front();
    ESP_LOGD(TAG, "TX %s", hex_text(data).c_str());
    esp_spp_write(this->handle_, data.size(), data.data());
    this->tx_.pop_front();
    this->last_tx_ = now;
  }

  const uint32_t elapsed = now - this->state_since_;
  switch (this->state_) {
    case State::WAITING:
      if (elapsed > RETRY_DELAY)
        this->connect_();
      break;
    case State::DISCOVERING:
    case State::CONNECTING:
      if (elapsed > CONNECT_TIMEOUT)
        this->retry_("La barra no responde");
      break;
    case State::HANDSHAKE:
      if (elapsed > HANDSHAKE_TIMEOUT) {
        ESP_LOGW(TAG, "Conectada, pero no contesta");
        this->retry_after_close_ = ++this->attempts_ < MAX_ATTEMPTS;
        this->disconnect_();
      } else if (now - this->input_asked_at_ > INPUT_INTERVAL) {
        // La barra se salta preguntas a veces: se repite hasta saber la entrada.
        this->queue_(GENERAL, 0x0B);
        this->input_asked_at_ = now;
      }
      break;
    case State::CLOSING:
      if (elapsed > CLOSE_TIMEOUT)
        this->link_lost_("Desconectada");
      break;
    case State::READY:
      if (this->restore_input_ >= 0 && now - this->restore_at_ > RESTORE_WAIT) {
        if (this->restore_tries_ < 3) {
          this->switch_back_();
        } else {
          ESP_LOGW(TAG, "La barra no ha vuelto a su entrada %02X", this->restore_input_);
          this->restore_input_ = -1;
        }
      }
      if (!this->unanswered_.empty() && now - this->ask_at_ > ASK_INTERVAL && this->tx_.empty())
        this->ask_missing_();
      // Recien conectada, la barra salta a Bluetooth y vuelve: las ordenes esperan a que se asiente.
      if (elapsed > SETTLE_TIME && this->restore_input_ < 0 && !this->pending_.empty()) {
        auto pending = std::move(this->pending_);
        this->pending_.clear();
        for (const auto &command : pending)
          this->apply_(command);
      }
      break;
    default:
      break;
  }
}

void LGSoundbar::handle_event_(const Event &event) {
  switch (event.type) {
    case Event::READY:
      this->set_state_(State::IDLE);
      this->status_("Desconectada");
      break;
    case Event::SCN_FOUND:
      if (this->state_ != State::DISCOVERING)
        break;
      ESP_LOGI(TAG, "Canal serie de la barra: %" PRIu32, event.value);
      this->scn_ = event.value;
      this->scn_cached_ = false;
      this->open_channel_();
      break;
    case Event::SCN_FAILED:
      if (this->state_ == State::DISCOVERING)
        {
        ESP_LOGW(TAG, "Busqueda fallida, codigo %" PRIu32, event.value);
        this->retry_("No se encuentra la barra");
      }
      break;
    case Event::OPENED:
      if (this->state_ != State::CONNECTING) {
        esp_spp_disconnect(event.value);  // llego tarde
        break;
      }
      this->handle_ = event.value;
      this->buffer_.clear();
      this->tx_.clear();
      this->input_ = this->initial_input_ = this->restore_input_ = -1;
      this->restore_tries_ = 0;
      this->tone_known_ = false;
      this->retry_after_close_ = false;
      this->input_asked_at_ = millis();
      this->special_eq_ = 0;
      this->last_tx_ = millis();
      this->set_state_(State::HANDSHAKE);
      this->status_("Leyendo estado");
      break;
    case Event::OPEN_FAILED:
    case Event::CLOSED:
      if (this->state_ == State::CONNECTING) {
        if (this->scn_cached_) {
          // El canal pudo cambiar: buscarlo otra vez una sola vez.
          this->scn_ = 0;
          this->scn_cached_ = false;
          this->connect_();
        } else {
          this->scn_ = 0;
          ESP_LOGW(TAG, "Conexion fallida, codigo %" PRIu32, event.value);
          this->retry_("La barra no acepta la conexion");
        }
      } else if (this->handle_ != 0) {
        if (this->state_ == State::HANDSHAKE)  // cortada antes de decir nada
          this->retry_after_close_ = ++this->attempts_ < MAX_ATTEMPTS;
        this->link_lost_("Desconectada");
      }
      break;
    case Event::PAIRED:
      ESP_LOGI(TAG, "Emparejada con la barra");
      break;
    case Event::PAIR_FAILED:
      ESP_LOGW(TAG, "Emparejamiento fallido (%" PRIu32 "). Pon la barra en Bluetooth y prueba otra vez", event.value);
      break;
  }
}

void LGSoundbar::connect_() {
  if (this->scn_ != 0) {
    this->scn_cached_ = true;
    this->open_channel_();
    return;
  }
  this->set_state_(State::DISCOVERING);
  this->status_("Buscando la barra");
  if (esp_spp_start_discovery(this->address_.data()) != ESP_OK)
    this->fail_("No se pudo iniciar la busqueda");
}

void LGSoundbar::open_channel_() {
  this->set_state_(State::CONNECTING);
  this->status_("Conectando");
  if (esp_spp_connect(ESP_SPP_SEC_AUTHENTICATE | ESP_SPP_SEC_ENCRYPT, ESP_SPP_ROLE_MASTER, this->scn_,
                      this->address_.data()) != ESP_OK)
    this->fail_("No se pudo iniciar la conexion");
}

void LGSoundbar::disconnect_() {
  if (this->handle_ == 0)
    return;
  this->tx_.clear();
  this->set_state_(State::CLOSING);
  esp_spp_disconnect(this->handle_);
}

void LGSoundbar::link_lost_(const char *reason) {
  this->handle_ = 0;
  this->scn_ = 0;  // el canal cambia entre encendidos de la barra: se busca cada vez
  this->tx_.clear();
  this->buffer_.clear();
  this->restore_input_ = -1;
  if (this->retry_after_close_) {
    // Se conserva la orden de conectar y se vuelve a intentar enseguida.
    this->retry_after_close_ = false;
    this->status_("Reintentando");
    this->set_state_(State::WAITING);
    return;
  }
  this->pending_.clear();
  this->set_state_(State::IDLE);
  if (this->connection_switch_ != nullptr)
    this->connection_switch_->publish_state(false);
  this->status_(reason);
}

void LGSoundbar::retry_(const char *reason) {
  if (++this->attempts_ >= MAX_ATTEMPTS) {
    this->fail_(reason);
    return;
  }
  ESP_LOGW(TAG, "%s; intento %u de %u", reason, this->attempts_ + 1, MAX_ATTEMPTS);
  this->status_("Reintentando");
  this->set_state_(State::WAITING);
}

void LGSoundbar::ask_missing_() {
  if (this->ask_rounds_ >= MAX_ASK_ROUNDS) {
    ESP_LOGW(TAG, "Ajustes sin respuesta de la barra: %s", hex_text(this->unanswered_).c_str());
    this->unanswered_.clear();
    return;
  }
  if (this->ask_rounds_ > 0)
    ESP_LOGI(TAG, "Vuelvo a preguntar: %s", hex_text(this->unanswered_).c_str());
  for (uint8_t minor : this->unanswered_)
    this->queue_(UTILITY, minor);
  this->ask_rounds_++;
  this->ask_at_ = millis();
}

void LGSoundbar::fail_(const char *reason) {
  // Con el canal abierto lo cierra disconnect_(); aqui solo se informa.
  this->pending_.clear();
  if (this->handle_ == 0)
    this->set_state_(State::IDLE);
  if (this->connection_switch_ != nullptr)
    this->connection_switch_->publish_state(false);
  this->status_(reason);
}

// ---------- Protocolo ----------

void LGSoundbar::queue_(uint8_t major, uint8_t minor, std::vector<uint8_t> payload) {
  std::vector<uint8_t> data = {0x41, 0x54, major, minor, static_cast<uint8_t>(payload.size())};
  uint8_t sum = payload.size();
  for (uint8_t b : payload) {
    data.push_back(b);
    sum += b;
  }
  data.push_back(static_cast<uint8_t>(-sum));
  this->tx_.push_back(std::move(data));
}

void LGSoundbar::parse_() {
  auto &buf = this->buffer_;
  size_t pos = 0;
  while (buf.size() - pos >= 6) {
    if (buf[pos] != 0x41 || buf[pos + 1] != 0x54) {
      pos++;
      continue;
    }
    const size_t length = buf[pos + 4];
    if (buf.size() - pos < length + 6)
      break;
    uint8_t sum = length;
    for (size_t i = 0; i < length; i++)
      sum += buf[pos + 5 + i];
    if (static_cast<uint8_t>(-sum) != buf[pos + 5 + length]) {
      pos += 2;
      continue;
    }
    Frame frame{buf[pos + 2], buf[pos + 3], {buf.begin() + pos + 5, buf.begin() + pos + 5 + length}};
    pos += length + 6;
    this->handle_frame_(frame);
  }
  if (pos > 0 && pos <= buf.size())
    buf.erase(buf.begin(), buf.begin() + pos);
}

void LGSoundbar::start_handshake_() {
  this->queue_(GENERAL, 0x15);
  this->queue_(GENERAL, 0x16);
  this->queue_(GENERAL, 0x17, {0x1F});
  this->queue_(GENERAL, 0x04);
  this->queue_(GENERAL, 0x06);
  this->queue_(GENERAL, 0x08);
  this->queue_(GENERAL, 0x24);
  this->query_input_();
  // Sin datos solo preguntan: niveles, interruptores, EQ especial, subwoofer y traseros.
  this->unanswered_.clear();
  for (const auto &level : this->levels_)
    this->unanswered_.push_back(level.minor);
  for (uint8_t minor : {0x09, 0x1C, 0x1D, 0x22, 0x2A, 0x2C, 0x25, 0x43})
    this->unanswered_.push_back(minor);
  this->ask_rounds_ = 0;
  this->ask_missing_();
}

void LGSoundbar::query_input_() {
  const uint8_t input = this->input_;
  this->queue_(input, 0x03);
  this->queue_(input, 0x4A);
  this->queue_(input, 0x72);
}

void LGSoundbar::switch_back_() {
  uint8_t code = this->restore_input_;
  if (is_arc(code) && this->combined_arc_)
    code = IN_COMBINED_ARC;
  this->restore_tries_++;
  this->restore_at_ = millis();
  ESP_LOGI(TAG, "Volviendo a la entrada %02X", code);
  this->queue_(GENERAL, 0x01, {code});
}

void LGSoundbar::handle_input_(uint8_t input) {
  const int previous = this->input_;
  this->input_ = input;
  for (size_t i = 0; i < sizeof(INPUTS); i++) {
    if (same_input(INPUTS[i], input) && this->input_select_ != nullptr)
      this->input_select_->publish_state(i);
  }
  if (this->initial_input_ < 0) {
    // Primera respuesta: la entrada en la que estaba antes de conectar.
    this->initial_input_ = input;
    ESP_LOGI(TAG, "Entrada actual: %02X", input);
    this->start_handshake_();
    this->set_state_(State::READY);
    if (this->connection_switch_ != nullptr)
      this->connection_switch_->publish_state(true);
    this->status_("Conectada");
    return;
  }
  if (previous == input)
    return;
  if (this->restore_input_ >= 0 && same_input(input, this->restore_input_)) {
    ESP_LOGI(TAG, "La barra ha vuelto a su entrada");
    this->restore_input_ = -1;
  } else if (input == IN_BLUETOOTH && this->restore_tries_ == 0 && this->initial_input_ != IN_BLUETOOTH &&
             millis() - this->state_since_ < 5000) {
    // El salto a Bluetooth que provoca la propia conexion.
    this->restore_input_ = this->initial_input_;
    this->switch_back_();
  }
  this->query_input_();
}

void LGSoundbar::handle_frame_(const Frame &frame) {
  const auto &p = frame.payload;
  ESP_LOGD(TAG, "RX %02X/%02X %s", frame.major, frame.minor, hex_text(p).c_str());

  if (frame.major == GENERAL) {
    switch (frame.minor) {
      case 0x01:
      case 0x0B:
        if (!p.empty())
          this->handle_input_(p[0]);
        break;
      case 0x02:  // latido: hay que devolverlo
        this->queue_(GENERAL, 0x02);
        break;
      case 0x04:
        ESP_LOGI(TAG, "Entradas de la barra: %s", hex_text(p).c_str());
        break;
      case 0x06:
        if (p.size() >= 2)
          ESP_LOGI(TAG, "Temporizador de apagado: %s", p[1] == 1 ? "disponible" : "la barra no lo ofrece");
        break;
      case 0x24:
        ESP_LOGI(TAG, "Funciones 2 de la barra: %s", hex_text(p).c_str());
        break;
      case 0x08:
        if (p.size() >= 10) {
          ESP_LOGI(TAG, "Funciones de la barra: %s", hex_text(p).c_str());
          this->combined_arc_ = p[3] & 0x40;
        }
        break;
      case 0x16:
        if (!p.empty() && p[0] == 1)
          ESP_LOGW(TAG, "La barra dice estar en modo de emergencia (firmware)");
        break;
      default:
        break;
    }
    return;
  }

  if (frame.major == UTILITY) {
    this->handle_utility_(frame);
    return;
  }
  if (frame.major == 0x06 || frame.major == 0x0C)
    return;

  // El resto: ordenes de la entrada actual. Su primer byte ya dice cual es, aunque se saltara la pregunta.
  if (this->input_ < 0 && (is_arc(frame.major) || std::find(std::begin(INPUTS), std::end(INPUTS), frame.major) !=
                                                     std::end(INPUTS)))
    this->handle_input_(frame.major);
  switch (frame.minor) {
    case 0x02:
      if (p.size() >= 2) {
        this->volume_max_ = p[0] ? p[0] : 100;
        if (this->volume_number_ != nullptr)
          this->volume_number_->publish_state(roundf(p[1] * 100.0f / this->volume_max_));
      }
      break;
    case 0x03:
      if (p.size() >= 4) {
        if (this->mute_switch_ != nullptr)
          this->mute_switch_->publish_state(p[1] & 1);
        this->volume_max_ = p[2] ? p[2] : 100;
        if (this->volume_number_ != nullptr)
          this->volume_number_->publish_state(roundf(p[3] * 100.0f / this->volume_max_));
      }
      break;
    case 0x1D:
      if (!p.empty() && this->mute_switch_ != nullptr)
        this->mute_switch_->publish_state(p[0] == 1);
      break;
    case 0x4A:
      if (!p.empty() && this->night_mode_switch_ != nullptr)
        this->night_mode_switch_->publish_state(p[0] == 1);
      break;
    case 0x1F:
      this->handle_sound_(p);
      break;
    case 0x72:
      if (this->audio_format_text_ != nullptr) {
        std::string text;
        for (uint8_t b : p) {
          if (b >= 0x20 && b < 0x7F)
            text.push_back(b);
        }
        this->audio_format_text_->publish_state(text);
      }
      break;
    default:
      break;
  }
}

number::Number *LGSoundbar::number_for_(Control control) {
  switch (control) {
    case Control::WOOFER:
      return this->woofer_level_number_;
    case Control::CENTER:
      return this->center_level_number_;
    case Control::REAR:
      return this->rear_level_number_;
    case Control::OVERHEAD:
      return this->overhead_level_number_;
    case Control::DIALOG:
      return this->dialog_number_;
    case Control::AV_SYNC:
      return this->av_sync_number_;
    default:
      return nullptr;
  }
}

switch_::Switch *LGSoundbar::switch_for_(uint8_t minor) {
  switch (minor) {
    case 0x09:
      return this->drc_switch_;
    case 0x1C:
      return this->auto_volume_switch_;
    case 0x1D:
      return this->auto_power_switch_;
    case 0x22:
      return this->surround_switch_;
    case 0x2A:
      return this->neural_x_switch_;
    default:
      return nullptr;
  }
}

void LGSoundbar::handle_utility_(const Frame &frame) {
  const auto &p = frame.payload;
  if (p.empty())
    return;
  this->unanswered_.erase(std::remove(this->unanswered_.begin(), this->unanswered_.end(), frame.minor),
                          this->unanswered_.end());
  for (auto &level : this->levels_) {
    if (level.minor != frame.minor)
      continue;
    auto convert = [&level](uint8_t b) { return level.is_signed ? static_cast<int>(static_cast<int8_t>(b)) : b; };
    if (p.size() >= 3 && convert(p[1]) < convert(p[2])) {
      level.minimum = convert(p[1]);
      level.maximum = convert(p[2]);
    }
    ESP_LOGI(TAG, "Nivel %02X: %d (de %d a %d)", frame.minor, convert(p[0]), level.minimum, level.maximum);
    if (auto *number = this->number_for_(level.control))
      number->publish_state(convert(p[0]) * level.scale);
    return;
  }
  if (auto *sw = this->switch_for_(frame.minor)) {
    sw->publish_state(p[0] == 1);
    return;
  }
  switch (frame.minor) {
    case 0x14:
      if (p.size() >= 2 && this->sleep_timer_number_ != nullptr)
        this->sleep_timer_number_->publish_state(p[0] == 1 ? p[1] : 0);
      break;
    case 0x25:
      if (p[0] != 0xFF && this->subwoofer_binary_sensor_ != nullptr)
        this->subwoofer_binary_sensor_->publish_state(p[0] == 1);
      break;
    case 0x43:
      ESP_LOGI(TAG, "Altavoces traseros: %s", hex_text(p).c_str());
      if (p[0] != 0xFF && this->rear_binary_sensor_ != nullptr)
        this->rear_binary_sensor_->publish_state(p[0] == 1);
      break;
    case 0x2C: {
      this->special_eq_ = p[0] == 0xFF ? 0 : p[0];
      static const char *const NAMES[] = {"ninguno", "Dolby Atmos", "DTS:X", "sincronizado con la TV"};
      ESP_LOGI(TAG, "Modo especial: %s", this->special_eq_ < 4 ? NAMES[this->special_eq_] : "desconocido");
      break;
    }
    default:
      break;
  }
}

void LGSoundbar::publish_tone_() {
  if (this->bass_number_ != nullptr)
    this->bass_number_->publish_state(this->bass_);
  if (this->middle_number_ != nullptr && this->three_band_)
    this->middle_number_->publish_state(this->middle_);
  if (this->treble_number_ != nullptr)
    this->treble_number_->publish_state(this->treble_);
}

void LGSoundbar::handle_sound_(const std::vector<uint8_t> &p) {
  if (p.size() < 2)
    return;
  switch (p[0]) {
    case 0x00: {
      for (size_t i = 0; i < sizeof(MODES); i++) {
        // 37 y 51 son los dos Bass Blast
        if (MODES[i] == p[1] || (MODES[i] == 0x37 && p[1] == 0x51)) {
          if (this->sound_mode_select_ != nullptr)
            this->sound_mode_select_->publish_state(i);
          return;
        }
      }
      ESP_LOGW(TAG, "Modo de sonido desconocido: %02X", p[1]);
      break;
    }
    case 0x01:
    case 0x03: {
      this->three_band_ = p[0] == 0x01;
      if (p.size() < (this->three_band_ ? 4 : 3))
        return;
      ESP_LOGI(TAG, "Tono: %s", hex_text(p).c_str());
      this->bass_ = static_cast<int8_t>(p[1]);
      if (this->three_band_)
        this->middle_ = static_cast<int8_t>(p[2]);
      this->treble_ = static_cast<int8_t>(p[this->three_band_ ? 3 : 2]);
      this->tone_known_ = true;
      this->publish_tone_();
      break;
    }
    case 0x04:
      ESP_LOGI(TAG, "Margenes de tono: %s", hex_text(p).c_str());
      break;
    case 0x02:
    case 0x05: {
      ESP_LOGI(TAG, "Modos de sonido de la barra: %s", hex_text(p).c_str());
      if (p[0] != 0x05 || this->supported_text_ == nullptr)
        return;
      std::string text;
      for (size_t n = 1; n < p.size(); n++) {
        if (!text.empty())
          text += ", ";
        const char *name = nullptr;
        for (size_t i = 0; i < sizeof(MODES); i++) {
          if (MODES[i] == p[n])
            name = MODE_NAMES[i];
        }
        text += name != nullptr ? std::string(name) : hex_text({p[n]});
      }
      this->supported_text_->publish_state(text);
      break;
    }
    default:
      break;
  }
}

// ---------- Ordenes ----------

void LGSoundbar::request(Control control, int value) {
  static const char *const NAMES[] = {
      "conexion", "silencio", "modo noche", "DRC",      "volumen automatico", "encendido automatico", "envolvente",
      "Neural X", "volumen",  "subwoofer",  "central",  "traseros",           "superiores",           "graves",
      "medios",   "agudos",   "dialogo",    "sincronia", "temporizador",      "entrada",              "modo de sonido",
      "apagar"};
  ESP_LOGI(TAG, "Orden recibida: %s = %d", NAMES[static_cast<uint8_t>(control)], value);
  if (control == Control::CONNECTION && value == 0) {
    this->pending_.clear();
    this->retry_after_close_ = false;
    if (this->state_ == State::READY || this->state_ == State::HANDSHAKE) {
      this->disconnect_();
    } else if (this->state_ != State::CLOSING && this->state_ != State::OFF) {
      // Si aun estaba conectando, se abandona: al abrirse tarde se cierra sola.
      this->set_state_(State::IDLE);
      this->status_("Desconectada");
      if (this->connection_switch_ != nullptr)
        this->connection_switch_->publish_state(false);
    }
    return;
  }
  if ((this->state_ == State::CLOSING && !this->retry_after_close_) || this->state_ == State::OFF) {
    if (this->connection_switch_ != nullptr)
      this->connection_switch_->publish_state(false);
    return;
  }
  if (control == Control::VOLUME && this->state_ != State::READY) {
    // Un volumen pedido sin conexion no se guarda: podria sonar de golpe al conectar.
    ESP_LOGW(TAG, "Volumen ignorado: la barra no esta conectada");
    if (this->volume_number_ != nullptr && this->volume_number_->has_state())
      this->volume_number_->publish_state(this->volume_number_->state);
    return;
  }
  // Solo cuenta la ultima orden de cada tipo hasta que se envia.
  this->pending_.erase(std::remove_if(this->pending_.begin(), this->pending_.end(),
                                      [control](const Command &c) { return c.control == control; }),
                       this->pending_.end());
  this->pending_.push_back({control, value});
  if (this->state_ == State::IDLE) {
    this->attempts_ = 0;
    this->connect_();
  }
}

void LGSoundbar::apply_(const Command &command) {
  const uint8_t input = this->input_;
  const uint8_t value = static_cast<uint8_t>(command.value);
  switch (command.control) {
    case Control::CONNECTION:
      if (this->connection_switch_ != nullptr)
        this->connection_switch_->publish_state(true);
      break;
    case Control::VOLUME: {
      const uint8_t volume = lroundf(clamp(command.value, 0, 100) * this->volume_max_ / 100.0f);
      this->queue_(input, 0x02, {this->volume_max_, volume});
      break;
    }
    case Control::MUTE:
      this->queue_(input, 0x1D, {value});
      break;
    case Control::NIGHT_MODE:
      this->queue_(input, 0x4A, {value});
      break;
    case Control::SOUND_MODE:
      if (value < sizeof(MODES))
        this->queue_(input, 0x1F, {0x00, MODES[value]});
      break;
    case Control::INPUT:
      if (value < sizeof(INPUTS)) {
        this->restore_input_ = INPUTS[value];
        this->restore_tries_ = 0;
        this->switch_back_();
      }
      break;
    case Control::WOOFER:
    case Control::CENTER:
    case Control::REAR:
    case Control::OVERHEAD:
    case Control::DIALOG:
    case Control::AV_SYNC:
      for (const auto &level : this->levels_) {
        if (level.control == command.control) {
          const int step = clamp(command.value / level.scale, level.minimum, level.maximum);
          this->queue_(UTILITY, level.minor, {static_cast<uint8_t>(step)});
          this->queue_(UTILITY, level.minor);  // y se relee lo que ha quedado
        }
      }
      break;
    case Control::BASS:
    case Control::MIDDLE:
    case Control::TREBLE:
      if (!this->tone_known_) {
        // Se envian juntos: sin conocer el otro valor se cambiaria sin querer.
        ESP_LOGW(TAG, "La barra aun no ha dicho su tono; no se cambia");
        break;
      }
      if (command.control == Control::BASS)
        this->bass_ = static_cast<int8_t>(command.value);
      if (command.control == Control::MIDDLE)
        this->middle_ = static_cast<int8_t>(command.value);
      if (command.control == Control::TREBLE)
        this->treble_ = static_cast<int8_t>(command.value);
      if (this->three_band_) {
        this->queue_(input, 0x1F,
                     {0x01, static_cast<uint8_t>(this->bass_), static_cast<uint8_t>(this->middle_),
                      static_cast<uint8_t>(this->treble_)});
      } else {
        this->queue_(input, 0x1F, {0x03, static_cast<uint8_t>(this->bass_), static_cast<uint8_t>(this->treble_)});
      }
      break;
    case Control::DRC:
      this->queue_(UTILITY, 0x09, {value});
      this->queue_(UTILITY, 0x09);
      break;
    case Control::AUTO_VOLUME:
      this->queue_(UTILITY, 0x1C, {value});
      this->queue_(UTILITY, 0x1C);
      break;
    case Control::AUTO_POWER:
      this->queue_(UTILITY, 0x1D, {value});
      this->queue_(UTILITY, 0x1D);
      break;
    case Control::SURROUND:
      this->queue_(UTILITY, 0x22, {value});
      this->queue_(UTILITY, 0x22);
      break;
    case Control::NEURAL_X:
      this->queue_(UTILITY, 0x2A, {value});
      this->queue_(UTILITY, 0x2A);
      break;
    case Control::SLEEP:
      this->queue_(UTILITY, 0x14, {static_cast<uint8_t>(command.value > 0), value});
      break;
    case Control::POWER_OFF:
      this->queue_(GENERAL, 0x0A, {0x00});
      break;
  }
}

}  // namespace esphome::lg_soundbar_bt

#endif
