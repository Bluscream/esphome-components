#pragma once
#include "esphome/core/defines.h"
#if defined(USE_SWITCH) && defined(USE_HID_DEVICE_KEYBOARD)

#include <vector>

#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "hid_device.h"

namespace esphome::hid_device {

// While on, presses its keys one after another: to get into a BIOS or its boot menu.
class KeyLoopSwitch : public switch_::Switch, public Component, public Parented<HidDevice> {
 public:
  void add_key(const char *key) { this->keys_.push_back(key); }
  void set_timing(uint32_t every_ms, uint32_t timeout_ms) {
    this->every_ = every_ms;
    this->timeout_ = timeout_ms;
  }
  // Never on after a restart of the ESP: it would type into whatever is running then.
  void setup() override { this->publish_state(false); }
  void dump_config() override {
    static const char *const TAG = "hid_device.switch";
    LOG_SWITCH("", "HID key loop", this);
  }

 protected:
  void write_state(bool state) override {
    this->cancel_interval("keys");
    if (state) {
      this->next_ = 0;
      this->started_ = millis();
      this->parent_->start_key_loop(this);
      this->set_interval("keys", this->every_, [this]() { this->press_next_(); });
    } else {
      this->parent_->stop_key_loop(this);
    }
    this->publish_state(state);
  }

  // Goes on while the computer is away: its restart is just what this is for.
  void press_next_() {
    // Only one at a time: the one switched on last.
    if (millis() - this->started_ >= this->timeout_ || !this->parent_->is_key_loop(this)) {
      this->write_state(false);
    } else if (this->parent_->is_connected() && this->parent_->is_idle()) {
      this->parent_->press_key(this->keys_[this->next_]);
      this->next_ = (this->next_ + 1) % this->keys_.size();
    }
  }

  std::vector<const char *> keys_;
  uint32_t every_{0};
  uint32_t timeout_{0};
  uint32_t started_{0};
  size_t next_{0};
};

}  // namespace esphome::hid_device

#endif  // USE_SWITCH && USE_HID_DEVICE_KEYBOARD
