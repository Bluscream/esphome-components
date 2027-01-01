#include "hid_device.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <iterator>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif
#ifdef USE_NETWORK
#include "esphome/components/network/util.h"
#endif

namespace esphome::hid_device {

static const char *const TAG = "hid_device";

// Text never goes to the log: it may be a password.

static constexpr int MAX_MOUSE_STEP = 127;
static constexpr int MAX_MOUSE_MOVE = 10000;
// A computer that polls the device takes a report within milliseconds. When nothing is taken for this
// long it is off, asleep or restarting, and old key strokes must not surprise whatever comes up next.
static constexpr uint32_t STUCK_TIMEOUT_MS = 2000;

static bool remote_control_present() {
#ifdef USE_NETWORK
  if (!network::is_connected())
    return false;
#endif
#ifdef USE_API
  if (api::global_api_server != nullptr)
    return api::global_api_server->is_connected();
#endif
  return true;
}

void HidDevice::setup() {
  if (!this->transport_->setup()) {
    this->mark_failed();
    return;
  }
  this->transport_->plug(this->functions_);
}

void HidDevice::dump_config() {
  ESP_LOGCONFIG(TAG,
                "HID device:\n"
                "  Keyboard: %s, mouse: %s, media keys: %s, gamepad: %s\n"
                "  Key delay: %" PRIu32 " ms\n"
                "  Release on network loss: %s\n"
                "  Connected: %s",
                YESNO((this->functions_ & mask_(Function::KEYBOARD)) != 0),
                YESNO((this->functions_ & mask_(Function::MOUSE)) != 0),
                YESNO((this->functions_ & mask_(Function::MEDIA)) != 0),
                YESNO((this->functions_ & mask_(Function::GAMEPAD)) != 0), this->key_delay_,
                YESNO(this->release_on_network_loss_), YESNO(this->is_connected()));
  this->transport_->dump_config();
}

void HidDevice::loop() {
  this->transport_->loop();
  this->check_connection_();
  this->check_network_();
  if (this->neutral_pending_ != 0)
    this->send_neutral_();
  if (!this->engine_.empty())
    this->send_next_();
}

void HidDevice::check_connection_() {
  const bool connected = this->is_connected();
  const uint32_t session = this->transport_->session();
  if (session != this->session_) {
    // A restart of the computer, possibly within one pass of the loop.
    this->session_ = session;
    this->engine_.reset();
    this->neutral_pending_ = connected ? this->functions_ : 0;
  }
  if (connected == this->was_connected_)
    return;
  this->was_connected_ = connected;
  ESP_LOGI(TAG, "Computer %s", connected ? "connected" : "disconnected");
  // Nothing held may survive into the next session, and a gamepad has to report its centre once:
  // until then a system may take its sticks for pushed into a corner.
  if (connected) {
    this->neutral_pending_ = this->functions_;
  } else if (!this->transport_->accepts_input()) {
    this->release_all();
    this->neutral_pending_ = 0;
  }
  this->connection_callback_.call(connected);
}

void HidDevice::check_network_() {
  if (!this->release_on_network_loss_ && this->restart_after_ == 0)
    return;
  const bool present = remote_control_present();
  if (present) {
    this->lost_ = false;
  } else if (this->had_network_) {
    this->lost_ = true;
    this->lost_at_ = millis();
  }
  // Once per loss: without a connection since the start lost_ stays false. So there is no endless row of
  // restarts while the network is down, and the fallback hotspot stays usable.
  if (this->lost_ && this->restart_after_ != 0 && this->key_loop_ == nullptr &&
      millis() - this->lost_at_ >= this->restart_after_) {
    ESP_LOGW(TAG, "No network or API connection for too long; restarting");
    App.safe_reboot();
  }
  // Also during a key loop, which goes on with its next key: a held key must not stay down.
  if (this->release_on_network_loss_ && this->had_network_ && !present && this->engine_.active()) {
    ESP_LOGW(TAG, "Network or API connection lost; releasing everything");
    this->release_all();
  }
  this->had_network_ = present;
}

void HidDevice::send_neutral_() {
  for (uint8_t left = this->neutral_pending_; left != 0; left &= static_cast<uint8_t>(left - 1)) {
    const auto function = static_cast<Function>(__builtin_ctz(left));
    if (this->transport_->ready(function) && this->transport_->send(this->engine_.current(function))) {
      this->neutral_pending_ &= static_cast<uint8_t>(~mask_(function));
      this->last_sent_ = this->waiting_since_ = millis();
    }
  }
}

void HidDevice::send_next_() {
  const uint32_t now = millis();
  const Function function = this->engine_.next_function();
  if ((this->neutral_pending_ & mask_(function)) != 0 || !this->transport_->ready(function)) {
    if (now - this->waiting_since_ > STUCK_TIMEOUT_MS) {
      ESP_LOGW(TAG, "The computer does not read this function; dropped its input");
      this->engine_.reset(function);
      this->transport_->flush();
      // The flush may have hit reports of other functions as well; repeat their present state.
      this->neutral_pending_ = this->functions_;
      this->waiting_since_ = now;
    }
  } else if (now - this->last_sent_ >= this->wait_) {
    this->wait_ = this->engine_.next_is_motion() ? 0 : this->key_delay_;
    this->last_sent_ = this->waiting_since_ = now;
    // If this fails the state is kept, so repeating the present report loses at most a movement.
    if (!this->transport_->send(this->engine_.next()))
      this->neutral_pending_ |= mask_(function);
  }
  if (this->engine_.empty())
    this->fast_loop_.stop();
}

bool HidDevice::can_queue_(Function function, size_t commands) {
  if ((this->functions_ & mask_(function)) == 0) {
    ESP_LOGW(TAG, "Ignored: that function is unplugged or not configured");
    return false;
  }
  if (!this->transport_->accepts_input()) {
    ESP_LOGW(TAG, "Ignored: no computer is connected");
    return false;
  }
  if (!this->engine_.has_room(commands)) {
    ESP_LOGW(TAG, "Ignored: too much input is still waiting");
    return false;
  }
  if (this->engine_.empty())
    this->waiting_since_ = millis();
  this->fast_loop_.start();
  return true;
}

void HidDevice::release_all() {
  this->engine_.reset();
  this->fast_loop_.stop();
  this->transport_->flush();
  this->neutral_pending_ = this->transport_->accepts_input() ? this->functions_ : 0;
}

void HidDevice::reconnect() {
  this->release_all();
  this->transport_->reconnect();
}

void HidDevice::plug(Function function, bool plugged) {
  const auto functions = static_cast<uint8_t>(plugged ? this->functions_ | mask_(function)
                                                      : this->functions_ & ~mask_(function));
  if (functions == this->functions_ || this->is_failed())
    return;
  this->release_all();
  this->functions_ = functions;
  this->neutral_pending_ = 0;
  this->transport_->plug(functions);
}

#ifdef USE_HID_DEVICE_KEYBOARD
void HidDevice::type_text(const std::string &text, Layout layout) {
  const auto strokes = text_to_strokes(text, layout);
  if (!strokes) {
    ESP_LOGW(TAG, "Ignored: the text has a character that is not on this keyboard layout");
    return;
  }
  if (strokes->empty() || !this->can_queue_(Function::KEYBOARD, strokes->size()))
    return;
  for (const auto &stroke : *strokes)
    this->engine_.push({Op::KEY_TAP, {stroke.modifiers, stroke.usage}});
}

void HidDevice::type_text(const std::string &text, const std::string &layout) {
  if (layout.empty()) {
    this->type_text(text);
  } else if (layout == "de") {
    this->type_text(text, Layout::DE);
  } else if (layout == "us") {
    this->type_text(text, Layout::US);
  } else {
    ESP_LOGW(TAG, "Ignored: the layout must be us or de");
  }
}

void HidDevice::key_(Op op, const std::string &combo) {
  const auto stroke = parse_combo(combo);
  if (!stroke) {
    ESP_LOGW(TAG, "Ignored: unknown key name");
    return;
  }
  if (this->can_queue_(Function::KEYBOARD, 1))
    this->engine_.push({op, {stroke->modifiers, stroke->usage}});
}

void HidDevice::crash_windows() {
  this->release_all();
  if (!this->can_queue_(Function::KEYBOARD, std::size(CRASH_WINDOWS)))
    return;
  ESP_LOGW(TAG, "Sending the key sequence that crashes Windows");
  for (const auto &command : CRASH_WINDOWS)
    this->engine_.push(command);
}
#endif

#ifdef USE_HID_DEVICE_MOUSE
void HidDevice::move_mouse(int x, int y, int wheel) {
  x = std::clamp(x, -MAX_MOUSE_MOVE, MAX_MOUSE_MOVE);
  y = std::clamp(y, -MAX_MOUSE_MOVE, MAX_MOUSE_MOVE);
  wheel = std::clamp(wheel, -MAX_MOUSE_STEP, MAX_MOUSE_STEP);
  const int steps = (std::max(std::abs(x), std::abs(y)) + MAX_MOUSE_STEP - 1) / MAX_MOUSE_STEP;
  const int reports = std::max(steps, wheel != 0 ? 1 : 0);
  if (reports == 0 || !this->can_queue_(Function::MOUSE, static_cast<size_t>(reports)))
    return;
  for (int left = reports; left > 0; left--) {
    const int step_x = x / left;
    const int step_y = y / left;
    x -= step_x;
    y -= step_y;
    this->engine_.push({Op::MOUSE_MOVE,
                        {static_cast<uint8_t>(step_x), static_cast<uint8_t>(step_y),
                         static_cast<uint8_t>(wheel)}});
    wheel = 0;
  }
}

void HidDevice::mouse_button_(Op op, const std::string &button) {
  const auto mask = parse_mouse_button(button);
  if (!mask) {
    ESP_LOGW(TAG, "Ignored: the button must be left, right, middle, back or forward");
    return;
  }
  if (this->can_queue_(Function::MOUSE, 1))
    this->engine_.push({op, {*mask}});
}
#endif

#ifdef USE_HID_DEVICE_MEDIA
void HidDevice::press_media(const std::string &key) {
  const auto usage = parse_media_key(key);
  if (!usage) {
    ESP_LOGW(TAG, "Ignored: unknown media key");
    return;
  }
  if (this->can_queue_(Function::MEDIA, 1))
    this->engine_.push({Op::MEDIA_TAP, {static_cast<uint8_t>(*usage), static_cast<uint8_t>(*usage >> 8)}});
}
#endif

#ifdef USE_HID_DEVICE_GAMEPAD
void HidDevice::pad_button_(Op op, const std::string &button) {
  const auto mask = parse_pad_button(button);
  if (!mask) {
    ESP_LOGW(TAG, "Ignored: unknown gamepad button");
    return;
  }
  if (this->can_queue_(Function::GAMEPAD, 1))
    this->engine_.push({op, {static_cast<uint8_t>(*mask), static_cast<uint8_t>(*mask >> 8)}});
}

void HidDevice::set_pad_axis(const std::string &name, float percent) {
  const auto axis = parse_pad_axis(name);
  if (!axis || std::isnan(percent)) {
    ESP_LOGW(TAG, "Ignored: unknown gamepad axis or value");
    return;
  }
  const float low = *axis >= PadAxis::LEFT_TRIGGER ? 0.0f : -100.0f;
  const auto value = static_cast<uint16_t>(
      static_cast<int16_t>(std::lround(std::clamp(percent, low, 100.0f) * 327.67f)));
  if (this->can_queue_(Function::GAMEPAD, 1)) {
    this->engine_.push(
        {Op::PAD_AXIS, {static_cast<uint8_t>(*axis), static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8)}});
  }
}
#endif

}  // namespace esphome::hid_device
