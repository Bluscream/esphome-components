#pragma once
// Runs the software USB engine: on the second core of a classic ESP32, bare metal, or in the GPIO
// interrupt of an ESP8266.

#include <cstdint>

#include "soft_usb_engine.h"

namespace esphome::hid_device::soft_usb {

struct Pins {
  uint8_t dm;
  uint8_t dp;
  uint8_t pullup;
};

// Call once. The descriptors must stay valid and readable without the flash cache.
void start(const Pins &pins, const DescriptorSet &descriptors);

// Replaces the descriptors. Only while detached, when no computer can ask for them.
void load(const DescriptorSet &descriptors);

// Detaches from the bus. Needed before a restart: the bootloader overwrites the memory that core 1
// of the ESP32 executes from.
void stop();

// Call from the main loop.
void watch_bus();

// Drops and restores the D- pull-up, which the host sees as unplugging and plugging in.
void set_attached(bool attached);

Shared &shared_state();

}  // namespace esphome::hid_device::soft_usb
