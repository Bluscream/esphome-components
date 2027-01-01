#pragma once

#include <string>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "input_engine.h"
#include "transport.h"

namespace esphome::hid_device {

// Keyboard, mouse, media keys and gamepad of one computer, over one transport.
class HidDevice : public Component {
 public:
  void set_transport(Transport *transport) { this->transport_ = transport; }
  void add_function(Function function) { this->functions_ |= mask_(function); }
  void set_key_delay(uint32_t delay_ms) { this->key_delay_ = delay_ms; }
  void set_release_on_network_loss(bool release) { this->release_on_network_loss_ = release; }
  void set_restart_on_network_loss(uint32_t after_ms) { this->restart_after_ = after_ms; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override { this->transport_->shutdown(); }
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  // True once a computer (firmware, boot loader or system) has set the device up.
  bool is_connected() const { return this->transport_->is_connected(); }
  template<typename F> void add_on_connection_callback(F &&callback) {
    this->connection_callback_.add(std::forward<F>(callback));
  }

  // Nothing is waiting to be sent.
  bool is_idle() { return this->engine_.empty() && this->neutral_pending_ == 0; }

  // At most one switch presses keys in a loop; while it does, the ESP does not restart itself.
  void start_key_loop(const void *owner) { this->key_loop_ = owner; }
  void stop_key_loop(const void *owner) {
    if (this->key_loop_ == owner)
      this->key_loop_ = nullptr;
  }
  bool is_key_loop(const void *owner) const { return this->key_loop_ == owner; }

  // Forgets everything still queued and lets go of all keys, buttons and sticks.
  void release_all();
  // Looks like unplugging and plugging in again.
  void reconnect();
  // Plugs one of the configured functions in or out. The others leave the computer for a moment, too.
  void plug(Function function, bool plugged);

#ifdef USE_HID_DEVICE_KEYBOARD
  void set_layout(Layout layout) { this->layout_ = layout; }
  void type_text(const std::string &text) { this->type_text(text, this->layout_); }
  void type_text(const std::string &text, Layout layout);
  // The layout as text ("us", "de" or empty for the configured one), for Home Assistant actions.
  void type_text(const std::string &text, const std::string &layout);
  void press_key(const std::string &combo) { this->key_(Op::KEY_TAP, combo); }
  void key_down(const std::string &combo) { this->key_(Op::KEY_DOWN, combo); }
  void key_up(const std::string &combo) { this->key_(Op::KEY_UP, combo); }
  // Lets go of everything, then sends CRASH_WINDOWS.
  void crash_windows();
#endif
#ifdef USE_HID_DEVICE_MOUSE
  void move_mouse(int x, int y, int wheel);
  void click_mouse(const std::string &button) { this->mouse_button_(Op::MOUSE_TAP, button); }
  void mouse_down(const std::string &button) { this->mouse_button_(Op::MOUSE_DOWN, button); }
  void mouse_up(const std::string &button) { this->mouse_button_(Op::MOUSE_UP, button); }
#endif
#ifdef USE_HID_DEVICE_MEDIA
  void press_media(const std::string &key);
#endif
#ifdef USE_HID_DEVICE_GAMEPAD
  void set_pad_format(PadFormat format) { this->engine_.set_pad_format(format); }
  void press_pad(const std::string &button) { this->pad_button_(Op::PAD_TAP, button); }
  void pad_down(const std::string &button) { this->pad_button_(Op::PAD_DOWN, button); }
  void pad_up(const std::string &button) { this->pad_button_(Op::PAD_UP, button); }
  // Sticks -100 to 100 (right and down positive), triggers 0 to 100.
  void set_pad_axis(const std::string &axis, float percent);
#endif

 protected:
  static constexpr uint8_t mask_(Function function) {
    return static_cast<uint8_t>(1U << static_cast<uint8_t>(function));
  }
  bool can_queue_(Function function, size_t commands);
  void key_(Op op, const std::string &combo);
  void mouse_button_(Op op, const std::string &button);
  void pad_button_(Op op, const std::string &button);
  void check_connection_();
  void check_network_();
  void send_neutral_();
  void send_next_();

  Transport *transport_{nullptr};
  InputEngine engine_;
  LazyCallbackManager<void(bool)> connection_callback_;
  HighFrequencyLoopRequester fast_loop_;
  uint32_t key_delay_{20};
  uint32_t wait_{0};
  uint32_t last_sent_{0};
  uint32_t waiting_since_{0};  // when the computer last took something, or the queue began to fill
  Layout layout_{Layout::US};
  uint8_t functions_{0};  // the ones plugged in at present
  uint8_t neutral_pending_{0};  // functions whose "nothing pressed" report still has to go out
  bool release_on_network_loss_{true};
  const void *key_loop_{nullptr};
  uint32_t restart_after_{0};  // 0: never
  uint32_t lost_at_{0};
  bool lost_{false};
  uint32_t session_{0};
  bool was_connected_{false};
  bool had_network_{false};
};

}  // namespace esphome::hid_device
