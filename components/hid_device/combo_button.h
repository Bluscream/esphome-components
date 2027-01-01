#pragma once
#include "esphome/core/defines.h"
#ifdef USE_BUTTON

#include "esphome/components/button/button.h"
#include "hid_device.h"

namespace esphome::hid_device {

#ifdef USE_HID_DEVICE_KEYBOARD
// Presses and releases one key or combination.
class KeyComboButton : public button::Button, public Parented<HidDevice> {
 public:
  void set_combo(const char *combo) { this->combo_ = combo; }

 protected:
  void press_action() override { this->parent_->press_key(this->combo_); }

  const char *combo_{""};
};

// Makes a Windows that is set up for it save a memory dump and restart.
class CrashWindowsButton : public button::Button, public Parented<HidDevice> {
 protected:
  void press_action() override { this->parent_->crash_windows(); }
};
#endif

#ifdef USE_HID_DEVICE_MEDIA
// Presses and releases one media key.
class MediaKeyButton : public button::Button, public Parented<HidDevice> {
 public:
  void set_key(const char *key) { this->key_ = key; }

 protected:
  void press_action() override { this->parent_->press_media(this->key_); }

  const char *key_{""};
};
#endif

}  // namespace esphome::hid_device

#endif  // USE_BUTTON
