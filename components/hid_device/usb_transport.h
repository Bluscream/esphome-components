#pragma once
#include "esphome/core/defines.h"
#if defined(USE_HID_DEVICE_SOFT_USB) || defined(USE_HID_DEVICE_NATIVE_USB)

#include <cstdio>
#include <cstring>
#include <string>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "transport.h"

namespace esphome::hid_device {

// The device as the computer sees it with one selection of functions plugged in.
struct UsbVariant {
  uint8_t functions{0};
  Bytes device;
  Bytes config;
  Bytes reports[4];
  Bytes bos;
  Bytes microsoft;
  Route routes[4];
};

// What the device calls itself.
enum class IdentityField : uint8_t { VENDOR_ID, PRODUCT_ID, MANUFACTURER, PRODUCT_NAME, SERIAL_NUMBER };

// What both kinds of USB share: a computer reads the descriptors only once, so plugging a function in or
// out means leaving the bus and coming back with other descriptors.
class UsbTransport : public Transport {
 public:
  static constexpr size_t NAME_SIZE = 31;  // with the final zero
  static constexpr size_t DEVICE_SIZE = 18;

  // The setters after this call describe the new variant. The first one has all functions.
  void add_variant() { this->variants_.emplace_next(); }
  void set_route(Function function, uint8_t interface, uint8_t report_id) {
    UsbVariant &variant = this->last_();
    variant.functions |= static_cast<uint8_t>(1U << static_cast<uint8_t>(function));
    variant.routes[static_cast<size_t>(function)] = {interface, report_id};
  }
  void set_device(const uint8_t *data, uint16_t size) { this->last_().device = {data, size}; }
  void set_config(const uint8_t *data, uint16_t size) { this->last_().config = {data, size}; }
  void set_report(uint8_t interface, const uint8_t *data, uint16_t size) {
    this->last_().reports[interface] = {data, size};
  }
  // Microsoft OS 2.0 descriptors for an Xbox pad next to other functions.
  void set_microsoft(const uint8_t *bos, uint16_t bos_size, const uint8_t *set, uint16_t set_size) {
    this->last_().bos = {bos, bos_size};
    this->last_().microsoft = {set, set_size};
  }
  // Printable ASCII of at most 30 characters; an empty serial number means none.
  void set_names(const char *manufacturer, const char *product, const char *serial) {
    this->configured_names_[0] = manufacturer;
    this->configured_names_[1] = product;
    this->configured_names_[2] = serial;
    for (size_t i = 0; i < 3; i++)
      this->use_configured_name_(i);
  }

#ifdef USE_HID_DEVICE_IDENTITY_FIELDS
  std::string get_identity(IdentityField field) const {
    const auto index = static_cast<size_t>(field);
    if (index >= 2)
      return this->names_[index - 2];
    const uint8_t *device = this->variants_[0].device.data + 8 + index * 2;
    const unsigned id = this->ids_[index] != 0 ? this->ids_[index] : device[0] | (device[1] << 8);
    char text[5];
    snprintf(text, sizeof(text), "%04X", id & 0xFFFF);
    return text;
  }
  // Empty text goes back to the configured value. Returns false for text that cannot be used.
  bool set_identity(IdentityField field, const std::string &text) {
    const auto index = static_cast<size_t>(field);
    uint32_t id = 0;
    if (index < 2) {
      for (const char c : text) {
        const uint8_t digit = parse_hex_char(c);
        if (digit > 15)
          return false;
        id = (id << 4) | digit;
      }
      if (text.size() > 4 || (id == 0 && !text.empty()))
        return false;
      if (id == this->ids_[index])
        return true;
    } else {
      if (text.size() >= NAME_SIZE)
        return false;
      for (const char c : text) {
        if (c < ' ' || c > '~')
          return false;
      }
      if ((text.empty() ? this->configured_names_[index - 2] : text) == this->names_[index - 2])
        return true;
    }
    this->reconnect();
    if (index < 2) {
      this->ids_[index] = static_cast<uint16_t>(id);
    } else if (text.empty()) {
      this->use_configured_name_(index - 2);
    } else {
      std::memcpy(this->names_[index - 2], text.c_str(), text.size() + 1);
    }
    return true;
  }
  template<typename F> void add_on_identity_reset_callback(F &&callback) {
    this->identity_reset_callback_.add(std::forward<F>(callback));
  }
  void reset_identity() { this->identity_reset_callback_.call(); }
#endif

  void plug(uint8_t functions) override {
    this->plugged_ = functions;
    this->reconnect();
  }
  void reconnect() override {
    this->set_attached_(false);
    this->detached_ = true;
    this->detached_at_ = millis();
  }
  void loop() override {
    if (!this->detached_ || this->plugged_ == 0 || millis() - this->detached_at_ < DETACH_TIME_MS)
      return;
    for (const auto &variant : this->variants_) {
      if (variant.functions != this->plugged_)
        continue;
      if (!this->load_(variant))
        break;
      for (size_t i = 0; i < 4; i++)
        this->routes_[i] = variant.routes[i];
      this->detached_ = false;
      this->set_attached_(true);
      return;
    }
    // Only short of memory can lead here, which may pass.
    ESP_LOGE("hid_device.usb", "Cannot plug in yet: no memory for the descriptors");
    this->detached_at_ = millis();
  }

 protected:
  // Long enough for a computer to notice; also merges several switches that change together.
  static constexpr uint32_t DETACH_TIME_MS = 500;

  virtual void set_attached_(bool attached) = 0;
  // Called while detached.
  virtual bool load_(const UsbVariant &variant) = 0;

  UsbVariant &last_() { return this->variants_[this->variants_.size() - 1]; }
  void use_configured_name_(size_t index) {
    std::strncpy(this->names_[index], this->configured_names_[index], NAME_SIZE - 1);
  }
  // Copies the device descriptor and enters the identity.
  void make_device_(const UsbVariant &variant, uint8_t *device) const {
    std::memcpy(device, variant.device.data, DEVICE_SIZE);
#ifdef USE_HID_DEVICE_IDENTITY_FIELDS
    for (size_t i = 0; i < 2; i++) {
      if (this->ids_[i] != 0) {
        device[8 + i * 2] = static_cast<uint8_t>(this->ids_[i]);
        device[9 + i * 2] = static_cast<uint8_t>(this->ids_[i] >> 8);
      }
    }
#endif
    device[16] = this->names_[2][0] != '\0' ? 3 : 0;
  }

  StaticVector<UsbVariant, HID_DEVICE_USB_VARIANTS> variants_;
  const char *configured_names_[3]{"", "", ""};
  char names_[3][NAME_SIZE]{};  // manufacturer, product, serial number
#ifdef USE_HID_DEVICE_IDENTITY_FIELDS
  LazyCallbackManager<void()> identity_reset_callback_;
  uint16_t ids_[2]{};  // vendor and product, 0 for the configured one
#endif
  uint32_t detached_at_{0};
  uint8_t plugged_{0};
  bool detached_{true};
};

}  // namespace esphome::hid_device

#endif
