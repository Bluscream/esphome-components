#pragma once
// What the hub needs from a connection to the computer.

#include <cstddef>
#include <cstdint>

#include "input_engine.h"

namespace esphome::hid_device {

struct Bytes {
  const uint8_t *data{nullptr};
  uint16_t size{0};
};

// Where the reports of one function go.
struct Route {
  uint8_t interface{0};
  uint8_t report_id{0};  // 0: reports have no id
};

class Transport {
 public:
  virtual ~Transport() = default;

  void set_route(Function function, uint8_t interface, uint8_t report_id) {
    this->routes_[static_cast<size_t>(function)] = {interface, report_id};
  }

  // Returns false when the hardware or its driver refuses.
  virtual bool setup() = 0;
  virtual void loop() {}
  virtual void dump_config() = 0;
  // Before a restart: let go of the bus.
  virtual void shutdown() {}

  // A computer has set the device up and is awake.
  virtual bool is_connected() const = 0;
  // Input is accepted; a sleeping computer may be woken by it.
  virtual bool accepts_input() const { return this->is_connected(); }
  // The computer has taken the last report on the way that this function uses. Never wait for all of
  // them: a BIOS polls only the keyboard, and Linux polls a gamepad only while a program reads it.
  virtual bool ready(Function function) = 0;
  // Changes with every new session, also when the end of the last one was too short to notice.
  virtual uint32_t session() const = 0;
  // Only called when ready() is true. Returns false to be asked again later.
  virtual bool send(const Report &report) = 0;
  // Drops what the computer has not taken yet.
  virtual void flush() {}
  virtual void reconnect() {}
  // Shows the computer exactly these functions (bits of Function), none meaning unplugged.
  virtual void plug(uint8_t functions) {}

 protected:
  const Route &route_(Function function) const { return this->routes_[static_cast<size_t>(function)]; }

  Route routes_[4]{};
};

}  // namespace esphome::hid_device
