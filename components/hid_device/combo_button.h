#pragma once
#include "esphome/core/defines.h"
#if defined(USE_BUTTON) && defined(USE_HID_DEVICE_KEYBOARD)

#include "esphome/components/button/button.h"
#include "hid_device.h"

namespace esphome::hid_device {

// Presses and releases one key or combination.
class KeyComboButton : public button::Button, public Parented<HidDevice> {
 public:
  void set_combo(const char *combo) { this->combo_ = combo; }

 protected:
  void press_action() override { this->parent_->press_key(this->combo_); }

  const char *combo_{""};
};

}  // namespace esphome::hid_device

#endif  // USE_BUTTON && USE_HID_DEVICE_KEYBOARD
