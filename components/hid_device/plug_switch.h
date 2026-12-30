#pragma once
#include "esphome/core/defines.h"
#ifdef USE_SWITCH

#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"
#include "hid_device.h"

namespace esphome::hid_device {

// Plugs one function in or out while the device runs.
class PlugSwitch : public switch_::Switch, public Component, public Parented<HidDevice> {
 public:
  void set_function(Function function) { this->function_ = function; }
  // After the hub, and before its first loop() attaches to the computer.
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override {
    const auto state = this->get_initial_write_state();
    this->write_state(state.value_or(true));
  }
  void dump_config() override {
    static const char *const TAG = "hid_device.switch";
    LOG_SWITCH("", "HID plug", this);
  }

 protected:
  void write_state(bool state) override {
    this->parent_->plug(this->function_, state);
    this->publish_state(state);
  }

  Function function_{Function::KEYBOARD};
};

}  // namespace esphome::hid_device

#endif  // USE_SWITCH
