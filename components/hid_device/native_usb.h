#pragma once
#include "esphome/core/defines.h"
#ifdef USE_HID_DEVICE_NATIVE_USB

#include <atomic>

#include "tinyusb.h"
#include "tusb.h"
#include "usb_transport.h"

namespace esphome::hid_device {

// The USB hardware of an ESP32-S2 or S3, through TinyUSB.
class NativeUsbTransport : public UsbTransport {
 public:
  void set_pad(PadFormat format) { this->pad_ = format; }

  bool setup() override;
  void dump_config() override;
  void shutdown() override;
  bool is_connected() const override { return !this->detached_ && tud_mounted() && !tud_suspended(); }
  bool accepts_input() const override { return !this->detached_ && tud_mounted(); }
  bool ready(Function function) override;
  uint32_t session() const override { return this->sessions_.load(); }
  bool send(const Report &report) override;
  void loop() override;

  // For TinyUSB's callbacks, which have no argument for an object.
  const UsbVariant &current() const { return *this->current_; }

 protected:
  static void on_event_(tinyusb_event_t *event, void *arg);
  void set_attached_(bool attached) override;
  bool load_(const UsbVariant &variant) override;

  std::atomic<uint32_t> sessions_{0};
  const UsbVariant *current_{nullptr};
  // TinyUSB keeps pointers to these two for good, so other variants are copied into them.
  alignas(4) uint8_t device_[DEVICE_SIZE]{};
  alignas(4) uint8_t config_[160]{};
  const char *strings_[4]{"\x09\x04", this->names_[0], this->names_[1], this->names_[2]};
  char serial_[13]{};
  PadFormat pad_{PadFormat::GENERIC};
  bool wake_requested_{false};
};

}  // namespace esphome::hid_device

#endif  // USE_HID_DEVICE_NATIVE_USB
