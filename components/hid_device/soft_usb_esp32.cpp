#include "esphome/core/defines.h"
#if defined(USE_ESP32) && defined(USE_HID_DEVICE_SOFT_USB)
// The receiver has about 90 cycles per bit; ESPHome compiles for size.
#pragma GCC optimize("O2")

#include "soft_usb_core.h"
#include "soft_usb_gpio.h"

#include <driver/gpio.h>
#include <esp_attr.h>
#include <hal/efuse_hal.h>
#include <esp_cpu.h>
#include <esp_rom_gpio.h>
#include <esp_rom_sys.h>
#include <heap_memory_layout.h>
#include <soc/dport_reg.h>
#include <soc/gpio_reg.h>
#include <soc/gpio_sig_map.h>

#include "esphome/core/log.h"
#include "sdkconfig.h"

#if !CONFIG_FREERTOS_UNICORE
#error "soft_usb needs CONFIG_FREERTOS_UNICORE=y, because it takes over core 1."
#endif

extern "C" {
extern int _vector_table;                         // NOLINT: name given by ESP-IDF
void ets_set_appcpu_boot_addr(uint32_t address);  // ROM function
}

// ROM data and boot stack of core 1. A single-core ESP-IDF hands this range to the heap, but the ROM
// writes to it when core 1 starts.
SOC_RESERVE_MEMORY_REGION(0x3ffe3f20, 0x3ffe5230, hid_device_app_cpu_rom);

namespace esphome::hid_device::soft_usb {
namespace {

constexpr uint32_t CYCLES_PER_BIT = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * 1000000 / 1500000;
constexpr size_t STACK_WORDS = 1024;

constexpr GpioRegisters REGISTERS{GPIO_IN_REG, GPIO_OUT_W1TS_REG, GPIO_OUT_W1TC_REG, GPIO_ENABLE_W1TS_REG,
                                  GPIO_ENABLE_W1TC_REG};
using Io = GpioIo<REGISTERS, false>;

// Everything core 1 touches is in internal RAM: no const data that could be placed in flash.
DRAM_ATTR Io io;
DRAM_ATTR Shared shared;
DRAM_ATTR DescriptorSet descriptors;
DRAM_ATTR alignas(16) uint32_t stack[STACK_WORDS];
uint8_t pullup_pin;

[[noreturn]] IRAM_ATTR __attribute__((noinline)) void run_engine() {
  LowSpeedDevice<Io> device(io, shared, descriptors, CYCLES_PER_BIT);
  while (true)
    device.poll();
}

// Entered from the ROM on its own stack. Switches to ours with a call4, whose register window needs no
// more than the 16 bytes below the new stack pointer.
[[noreturn]] IRAM_ATTR void core1_entry() {
  // Written directly: the ESP-IDF function keeps its mask in memory shared with core 0.
  asm volatile("wsr.intenable %0\n rsync" : : "a"(0));
  esp_cpu_intr_set_ivt_addr(&_vector_table);
  asm volatile(
      "mov a1, %0\n"
      "callx4 %1\n"
      :
      : "a"(&stack[STACK_WORDS - 16]), "a"(&run_engine));
  __builtin_unreachable();
}

void setup_line(uint8_t pin) {
  const auto gpio = static_cast<gpio_num_t>(pin);
  gpio_reset_pin(gpio);
  gpio_set_pull_mode(gpio, GPIO_FLOATING);
  gpio_set_direction(gpio, GPIO_MODE_INPUT_OUTPUT);
  gpio_set_drive_capability(gpio, GPIO_DRIVE_CAP_2);
  esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
}

}  // namespace

Shared &shared_state() { return shared; }

void set_attached(bool attached) {
  const auto gpio = static_cast<gpio_num_t>(pullup_pin);
  if (attached) {
    gpio_set_level(gpio, 1);
    gpio_set_direction(gpio, GPIO_MODE_OUTPUT);
  } else {
    gpio_set_direction(gpio, GPIO_MODE_INPUT);
  }
}

void start(const Pins &pins, const DescriptorSet &set) {
  // Older chips can misread system registers while the other core uses the bus, and ESP-IDF leaves out
  // its workaround in single-core builds.
  if (efuse_hal_chip_revision() < 300)
    ESP_LOGW("hid_device.soft_usb", "ESP32 before revision 3: software USB may make it unstable");
  pullup_pin = pins.pullup;
  gpio_reset_pin(static_cast<gpio_num_t>(pins.pullup));
  gpio_set_pull_mode(static_cast<gpio_num_t>(pins.pullup), GPIO_FLOATING);
  io.setup(pins.dm, pins.dp);
  setup_line(pins.dm);
  setup_line(pins.dp);
  io.release();
  descriptors = set;

  // The order ESP-IDF uses to start core 1 in its dual-core build.
  ets_set_appcpu_boot_addr(0);
  esp_cpu_unstall(1);
  DPORT_REG_SET_BIT(DPORT_APPCPU_CTRL_B_REG, DPORT_APPCPU_CLKGATE_EN);
  DPORT_REG_CLR_BIT(DPORT_APPCPU_CTRL_C_REG, DPORT_APPCPU_RUNSTALL);
  DPORT_REG_SET_BIT(DPORT_APPCPU_CTRL_A_REG, DPORT_APPCPU_RESETTING);
  DPORT_REG_CLR_BIT(DPORT_APPCPU_CTRL_A_REG, DPORT_APPCPU_RESETTING);
  ets_set_appcpu_boot_addr(reinterpret_cast<uint32_t>(&core1_entry));
}

void load(const DescriptorSet &set) {
  descriptors = set;
  std::atomic_thread_fence(std::memory_order_seq_cst);
}

void watch_bus() {}

void stop() {
  set_attached(false);
  esp_cpu_stall(1);
  io.release();
}

}  // namespace esphome::hid_device::soft_usb

#endif  // USE_ESP32 && USE_HID_DEVICE_SOFT_USB
