#include "esphome/core/defines.h"
#if defined(USE_ESP8266) && defined(USE_HID_DEVICE_SOFT_USB)

#include <Arduino.h>

#include <new>

#include "soft_usb_core.h"
#include "soft_usb_gpio.h"

extern "C" {
#include <ets_sys.h>
#include <gpio.h>
#include <user_interface.h>
}

// The wiring and the idea of answering inside the GPIO interrupt come from cnlohr/espusb; the engine is
// the one of the ESP32. It needs 160 MHz: a host waits 7.5 bit times for an answer, and the interrupt has
// to be running before the 8-bit sync pattern that triggered it is over.
static_assert(F_CPU == 160000000L, "software USB on the ESP8266 needs board_build.f_cpu: 160000000L");

namespace esphome::hid_device::soft_usb {
namespace {

// 106.67 cycles; the error of 0.3 % is well inside the 1.5 % that low speed allows.
constexpr uint32_t CYCLES_PER_BIT = 107;

constexpr GpioRegisters REGISTERS{
    PERIPHS_GPIO_BASEADDR + GPIO_IN_ADDRESS, PERIPHS_GPIO_BASEADDR + GPIO_OUT_W1TS_ADDRESS,
    PERIPHS_GPIO_BASEADDR + GPIO_OUT_W1TC_ADDRESS, PERIPHS_GPIO_BASEADDR + GPIO_ENABLE_W1TS_ADDRESS,
    PERIPHS_GPIO_BASEADDR + GPIO_ENABLE_W1TC_ADDRESS};
// The engine only runs during packets, so a bus reset can go by unseen.
using Io = GpioIo<REGISTERS, true>;
using Engine = LowSpeedDevice<Io>;

Io io;
Shared shared;
DescriptorSet descriptors;
alignas(Engine) uint8_t engine_storage[sizeof(Engine)];
Engine *engine = nullptr;
uint8_t pullup_pin;
uint8_t dp_pin;

// D+ rises where a packet begins. Everything up to the end of the transaction is handled in here.
void IRAM_ATTR on_packet(void * /*arg*/, void * /*frame*/) {
  Engine &device = *engine;
  uint32_t last = io.now();
  uint32_t packets = shared.packets.load(std::memory_order_relaxed);
  while (true) {
    device.poll();
    const uint32_t seen = shared.packets.load(std::memory_order_relaxed);
    if (seen != packets) {
      packets = seen;
      last = io.now();
    }
    // The host sends the next packet of a transaction, or its ACK, within 7.5 bit times.
    if (!device.busy() || io.now() - last > CYCLES_PER_BIT * 20)
      break;
  }
  // Edges of the packets just handled.
  GPIO_REG_WRITE(GPIO_STATUS_W1TC_ADDRESS, GPIO_REG_READ(GPIO_STATUS_ADDRESS));
}

}  // namespace

Shared &shared_state() { return shared; }

void set_attached(bool attached) {
  pinMode(pullup_pin, attached ? OUTPUT : INPUT);
  digitalWrite(pullup_pin, attached ? HIGH : LOW);
}

void start(const Pins &pins, const DescriptorSet &set) {
  pullup_pin = pins.pullup;
  dp_pin = pins.dp;
  descriptors = set;
  io.setup(pins.dm, pins.dp);
  pinMode(pins.dm, INPUT);
  pinMode(pins.dp, INPUT);
  engine = new (engine_storage) Engine(io, shared, descriptors, CYCLES_PER_BIT);
  // Attached directly, not through Arduino's attachInterrupt: its dispatcher costs time that is needed
  // to catch the packet.
  ETS_GPIO_INTR_DISABLE();
  ETS_GPIO_INTR_ATTACH(on_packet, nullptr);
  gpio_pin_intr_state_set(GPIO_ID_PIN(dp_pin), GPIO_PIN_INTR_POSEDGE);
  GPIO_REG_WRITE(GPIO_STATUS_W1TC_ADDRESS, io.mask());
  ETS_GPIO_INTR_ENABLE();
}

void load(const DescriptorSet &set) {
  ETS_GPIO_INTR_DISABLE();
  descriptors = set;
  ETS_GPIO_INTR_ENABLE();
}

void watch_bus() {
  // The engine clears reports only while it runs, which needs a host; do it here as well.
  if (shared.flush.load(std::memory_order_relaxed)) {
    ETS_GPIO_INTR_DISABLE();
    if (!engine->busy()) {
      for (auto &slot : shared.reports)
        slot.full.store(false, std::memory_order_relaxed);
      shared.flush.store(false, std::memory_order_relaxed);
    }
    ETS_GPIO_INTR_ENABLE();
  }

  // Both lines low for longer than the 1.3 us of a keep-alive is a bus reset or a host without power.
  if (!shared.configured.load(std::memory_order_relaxed))
    return;
  const uint32_t begin = io.now();
  while (io.lines() == SE0) {
    if (io.now() - begin > CYCLES_PER_BIT * 16) {
      ETS_GPIO_INTR_DISABLE();
      engine->on_bus_reset();
      ETS_GPIO_INTR_ENABLE();
      return;
    }
  }
}

void stop() {
  ETS_GPIO_INTR_DISABLE();
  set_attached(false);
  io.release();
}

}  // namespace esphome::hid_device::soft_usb

#endif  // USE_ESP8266 && USE_HID_DEVICE_SOFT_USB
