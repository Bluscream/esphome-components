#pragma once
// The two bus lines through GPIO registers. ESP32 and ESP8266 differ only in the addresses.

#include <cstdint>

#include "soft_usb_engine.h"

namespace esphome::hid_device::soft_usb {

struct GpioRegisters {
  uint32_t in, set, clear, enable, disable;
};

template<GpioRegisters REGISTERS, bool MissesResets> class GpioIo {
 public:
  static constexpr bool MISSES_RESETS = MissesResets;

  void setup(uint8_t dm, uint8_t dp) {
    dm_ = dm;
    dp_ = dp;
    mask_ = (1U << dm) | (1U << dp);
  }
  USB_INLINE uint32_t now() const {
    uint32_t count;
    asm volatile("rsr %0, ccount" : "=a"(count));
    return count;
  }
  USB_INLINE uint32_t lines() const {
    const uint32_t in = reg_(REGISTERS.in);
    return ((in >> dm_) & 1) | (((in >> dp_) & 1) << 1);
  }
  // Through the set and clear registers, so other pins of the chip are never touched. Clearing first
  // makes both lines low for a moment, as in any crossing of real USB edges.
  USB_INLINE void write(uint32_t line) const {
    const uint32_t high = ((line & 1) << dm_) | ((line >> 1) << dp_);
    reg_(REGISTERS.clear) = mask_ ^ high;
    reg_(REGISTERS.set) = high;
  }
  USB_INLINE void drive() const { reg_(REGISTERS.enable) = mask_; }
  USB_INLINE void release() const { reg_(REGISTERS.disable) = mask_; }
  uint32_t mask() const { return mask_; }

 private:
  static USB_INLINE volatile uint32_t &reg_(uint32_t address) {
    return *reinterpret_cast<volatile uint32_t *>(address);
  }

  uint32_t dm_{0};
  uint32_t dp_{0};
  uint32_t mask_{0};
};

}  // namespace esphome::hid_device::soft_usb
