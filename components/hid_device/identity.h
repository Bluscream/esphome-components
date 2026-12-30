#pragma once
#include "esphome/core/defines.h"
#ifdef USE_HID_DEVICE_IDENTITY_FIELDS

#include "esphome/components/text/text.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "usb_transport.h"
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif

namespace esphome::hid_device {

// Changes one part of what the USB device calls itself. Empty text returns to the configured value.
class IdentityText : public text::Text, public Component, public Parented<UsbTransport> {
 public:
  void set_field(IdentityField field) { this->field_ = field; }
  // After the hub, and before its first loop() attaches to the computer.
  float get_setup_priority() const override { return setup_priority::DATA; }

  void setup() override {
    this->preference_ = this->make_entity_preference<Saved>();
    Saved saved{};
    if (this->preference_.load(&saved)) {
      saved.text[sizeof(saved.text) - 1] = '\0';
      this->parent_->set_identity(this->field_, saved.text);
    }
    this->publish_state(this->parent_->get_identity(this->field_));
    this->parent_->add_on_identity_reset_callback([this]() { this->control(""); });
  }
  void dump_config() override {
    static const char *const TAG = "hid_device.text";
    LOG_TEXT("", "USB identity", this);
  }

 protected:
  struct Saved {
    char text[UsbTransport::NAME_SIZE];
  };

  void control(const std::string &value) override {
    if (this->parent_->set_identity(this->field_, value)) {
      Saved saved{};
      std::memcpy(saved.text, value.c_str(), value.size());
      this->preference_.save(&saved);
    } else {
      ESP_LOGW("hid_device.text", "Ignored: ids are 1 to 4 hex digits and not 0, names are plain ASCII");
    }
    this->publish_state(this->parent_->get_identity(this->field_));
  }

  ESPPreferenceObject preference_;
  IdentityField field_{IdentityField::VENDOR_ID};
};

#ifdef USE_BUTTON
class ResetIdentityButton : public button::Button, public Parented<UsbTransport> {
 protected:
  void press_action() override { this->parent_->reset_identity(); }
};
#endif

}  // namespace esphome::hid_device

#endif  // USE_HID_DEVICE_IDENTITY_FIELDS
