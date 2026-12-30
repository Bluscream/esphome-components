#include "soft_usb.h"
#ifdef USE_HID_DEVICE_SOFT_USB

#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif

namespace esphome::hid_device {

static const char *const TAG = "hid_device.soft_usb";

#ifdef USE_ESP8266
// Only packets are seen, and a computer that listens asks every 10 ms.
static constexpr uint32_t SILENCE_MS = 1000;
#else
// A computer that is awake sends a keep-alive every millisecond.
static constexpr uint32_t SILENCE_MS = 100;
#endif

// Core 1 of the ESP32 has no flash cache, so everything it sends has to be in internal RAM.
static uint8_t *allocate(size_t size) {
#ifdef USE_ESP32
  return static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
#else
  return static_cast<uint8_t *>(malloc(size));  // NOLINT: one of a few long-lived copies
#endif
}

static bool copy_to_ram(soft_usb::Descriptor &descriptor, const uint8_t *data, size_t size) {
  if (size == 0)
    return true;
  uint8_t *copy = allocate(size);
  if (copy == nullptr)
    return false;
  std::memcpy(copy, data, size);
  descriptor = {copy, static_cast<uint16_t>(size)};
  return true;
}

static bool string_to_ram(soft_usb::Descriptor &descriptor, const char *text) {
  const size_t length = std::strlen(text);
  if (length == 0)
    return true;
  uint8_t data[2 + 2 * UsbTransport::NAME_SIZE];
  data[0] = static_cast<uint8_t>(2 + 2 * length);
  data[1] = 3;
  for (size_t i = 0; i < length; i++) {
    data[2 + i * 2] = static_cast<uint8_t>(text[i]);
    data[3 + i * 2] = 0;
  }
  return copy_to_ram(descriptor, data, data[0]);
}

static void release(const soft_usb::DescriptorSet &set) {
  const auto release_one = [](const soft_usb::Descriptor &descriptor) {
    free(const_cast<uint8_t *>(descriptor.data));  // NOLINT: from allocate()
  };
  release_one(set.device);
  release_one(set.config);
  for (const auto &descriptor : set.report)
    release_one(descriptor);
  for (const auto &descriptor : set.strings)
    release_one(descriptor);
}

// The hub plugs in a moment later: after a crash the computer has not noticed the restart yet and would
// go on repeating a key that was held.
bool SoftUsbTransport::setup() {
  soft_usb::start(this->pins_, this->descriptors_);
  soft_usb::set_attached(false);
  return true;
}

bool SoftUsbTransport::load_(const UsbVariant &variant) {
  static constexpr uint8_t LANGUAGES[] = {4, 3, 0x09, 0x04};  // US English
  static_assert(soft_usb::REPORT_ENDPOINTS == 2);
  uint8_t device[DEVICE_SIZE];
  this->make_device_(variant, device);
  soft_usb::DescriptorSet set{};
  bool copied = copy_to_ram(set.device, device, sizeof(device)) &&
                copy_to_ram(set.config, variant.config.data, variant.config.size) &&
                copy_to_ram(set.strings[0], LANGUAGES, sizeof(LANGUAGES));
  for (size_t i = 0; i < soft_usb::REPORT_ENDPOINTS; i++)
    copied = copied && copy_to_ram(set.report[i], variant.reports[i].data, variant.reports[i].size);
  for (size_t i = 0; i < 3; i++)
    copied = copied && string_to_ram(set.strings[i + 1], this->names_[i]);
  if (!copied) {
    release(set);
    return false;
  }
  soft_usb::index_config(set);
  soft_usb::load(set);
  release(this->descriptors_);
  this->descriptors_ = set;
  return true;
}

void SoftUsbTransport::loop() {
  soft_usb::watch_bus();
  const auto &shared = soft_usb::shared_state();
  // The time first: Wi-Fi can interrupt here for 200 ms, which must not look like silence on the bus.
  const uint32_t now = millis();
  const uint32_t traffic = shared.packets.load() + shared.keep_alives.load();
  if (traffic != this->traffic_) {
    this->traffic_ = traffic;
    this->traffic_at_ = now;
    this->awake_ = true;
  } else if (now - this->traffic_at_ > SILENCE_MS) {
    this->awake_ = false;
  }
#ifdef USE_HID_DEVICE_TRACE
  this->log_trace();
#endif
  UsbTransport::loop();
}

#ifdef USE_HID_DEVICE_TRACE
// One line per pass, so that the log keeps up.
void SoftUsbTransport::log_trace() {
  auto &trace = soft_usb::shared_state().trace;
  if (this->traced_ >= trace.count.load(std::memory_order_acquire))
    return;
  const auto &entry = trace.entries[this->traced_];
  char hex[format_hex_pretty_size(sizeof(entry.data))]{};
  // Payloads of the first 64 packets are only requests of the system, never typed text.
  ESP_LOGI(TAG, "trace %02" PRIu32 " t=%10" PRIu32 " %s size=%u bits=%u crc16=%u crc5=%u reply=%02X at=%d echo=%u data=%s",
           this->traced_, entry.time, (entry.flags & soft_usb::TRACE_ERROR) != 0 ? "ERR" : "ok ", entry.size, entry.bits,
           (entry.flags & soft_usb::TRACE_CRC16) != 0, (entry.flags & soft_usb::TRACE_CRC5) != 0, entry.reply,
           entry.reply_at, (entry.flags & soft_usb::TRACE_ECHO) != 0,
           format_hex_pretty_to(hex, entry.data, std::min<size_t>(entry.size, sizeof(entry.data)), ' '));
  this->traced_++;
}
#endif

void SoftUsbTransport::dump_config() {
  const auto &state = soft_usb::shared_state();
  ESP_LOGCONFIG(TAG,
                "  Software USB: D- GPIO%u, D+ GPIO%u, pull-up GPIO%u\n"
                "  Packets: %" PRIu32 ", receive errors: %" PRIu32 ", bus resets: %" PRIu32,
                this->pins_.dm, this->pins_.dp, this->pins_.pullup, state.packets.load(), state.errors.load(),
                state.resets.load());
}

bool SoftUsbTransport::ready(Function function) {
  const auto &shared = soft_usb::shared_state();
  return this->is_connected() && !shared.flush.load(std::memory_order_acquire) &&
         !shared.reports[this->route_(function).interface].full.load(std::memory_order_acquire);
}

bool SoftUsbTransport::send(const Report &report) {
  const Route &route = this->route_(report.function);
  auto &slot = soft_usb::shared_state().reports[route.interface];
  const size_t offset = route.report_id != 0 ? 1 : 0;
  slot.data[0] = route.report_id;
  slot.size = static_cast<uint8_t>(std::min(report.size + offset, soft_usb::MAX_PAYLOAD));
  std::memcpy(slot.data + offset, report.data, slot.size - offset);
  slot.full.store(true, std::memory_order_release);
  return true;
}

#ifdef USE_HID_DEVICE_TRACE
void SoftUsbTransport::reconnect() {
  this->traced_ = 0;
  soft_usb::shared_state().trace.count.store(0);
  UsbTransport::reconnect();
}
#endif

}  // namespace esphome::hid_device

#endif  // USE_HID_DEVICE_SOFT_USB
