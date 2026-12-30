#pragma once
#include "esphome/core/defines.h"
#ifdef USE_HID_DEVICE_SOFT_USB

#include "esphome/core/component.h"
#include "soft_usb_core.h"
#include "usb_transport.h"

namespace esphome::hid_device {

// USB low speed in software, on three GPIOs of a chip without USB hardware.
class SoftUsbTransport : public UsbTransport {
 public:
  void set_pins(uint8_t dm, uint8_t dp, uint8_t pullup) { this->pins_ = {dm, dp, pullup}; }

  bool setup() override;
  void loop() override;
  void dump_config() override;
  void shutdown() override { soft_usb::stop(); }
  bool is_connected() const override {
    return !this->detached_ && this->awake_ && soft_usb::shared_state().configured.load();
  }
  bool ready(Function function) override;
  uint32_t session() const override { return soft_usb::shared_state().resets.load(); }
  bool send(const Report &report) override;
  void flush() override { soft_usb::shared_state().flush.store(true, std::memory_order_release); }
#ifdef USE_HID_DEVICE_TRACE
  void reconnect() override;
  void log_trace();
#endif

 protected:
  void set_attached_(bool attached) override { soft_usb::set_attached(attached); }
  bool load_(const UsbVariant &variant) override;

  soft_usb::Pins pins_{};
  soft_usb::DescriptorSet descriptors_{};
  uint32_t traffic_{0};
  uint32_t traffic_at_{0};
  bool awake_{false};
#ifdef USE_HID_DEVICE_TRACE
  uint32_t traced_{0};
#endif
};

}  // namespace esphome::hid_device

#endif  // USE_HID_DEVICE_SOFT_USB
