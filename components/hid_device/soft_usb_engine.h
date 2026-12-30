#pragma once
// USB 1.1 low-speed HID device engine with one or two interfaces, each with one interrupt endpoint.
// It has no ESP dependencies: `Io` supplies the clock and the two bus lines, so the tests run the
// same code against a simulated host.
//
// Everything is force-inlined because the whole engine has to end up inside one IRAM function: core 1
// of the ESP32 runs it without a flash cache, the ESP8266 inside an interrupt.

#if __has_include("esphome/core/defines.h")
#include "esphome/core/defines.h"  // the selected functions; the tests set them on the command line
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>

#define USB_INLINE inline __attribute__((always_inline))

namespace esphome::hid_device::soft_usb {

// Bus state as (D+ << 1) | D-. At low speed the idle state J has D- high.
enum Line : uint32_t { SE0 = 0, J = 1, K = 2, SE1 = 3 };

enum Pid : uint8_t {
  PID_OUT = 0xE1,
  PID_IN = 0x69,
  PID_SETUP = 0x2D,
  PID_DATA0 = 0xC3,
  PID_DATA1 = 0x4B,
  PID_ACK = 0xD2,
  PID_NAK = 0x5A,
  PID_STALL = 0x1E,
};

static constexpr size_t MAX_PAYLOAD = 8;
static constexpr size_t REPORT_ENDPOINTS = 2;

struct Descriptor {
  const uint8_t *data;
  uint16_t size;
};

// All pointers must be readable without the flash cache.
struct DescriptorSet {
  Descriptor device;
  Descriptor config;
  Descriptor hid[REPORT_ENDPOINTS];     // HID class descriptor of each interface
  Descriptor report[REPORT_ENDPOINTS];  // report descriptor of each interface
  Descriptor strings[4];                // language list, manufacturer, product, serial number
  uint8_t protocol[REPORT_ENDPOINTS];   // boot protocol: 1 keyboard, 2 mouse
  uint8_t interfaces;
};

// Finds the parts of a configuration descriptor that hosts ask for one by one.
inline void index_config(DescriptorSet &set) {
  const uint8_t *data = set.config.data;
  uint8_t current = 0;
  for (size_t at = 0; at + 1 < set.config.size && data[at] != 0; at += data[at]) {
    if (data[at + 1] == 4) {
      current = data[at + 2];
      if (current >= REPORT_ENDPOINTS)
        return;
      set.protocol[current] = data[at + 7];
      set.interfaces = static_cast<uint8_t>(current + 1);
    } else if (data[at + 1] == 0x21) {
      set.hid[current] = {data + at, data[at]};
    }
  }
}

// One pending input report. The control side fills it while `full` is false; the engine clears `full`
// once the host has acknowledged the report.
struct ReportSlot {
  std::atomic<bool> full{false};
  uint8_t size{0};
  uint8_t data[MAX_PAYLOAD]{};
};

// The first packets after the device was plugged in, for finding out why a computer refuses it.
struct TraceEntry {
  uint32_t time;     // cycles, end of the packet
  uint8_t size;      // bytes received; 0 with an error: not even the PID
  uint8_t flags;     // see TRACE_*
  uint8_t reply;     // PID of the answer, 0 for none
  uint8_t bits;      // where an unreadable packet ended
  int16_t reply_at;  // when the first bit of the answer went out, in cycles after the packet
  uint8_t data[11];
};
static constexpr uint8_t TRACE_ERROR = 1;
static constexpr uint8_t TRACE_CRC16 = 2;
static constexpr uint8_t TRACE_CRC5 = 4;
static constexpr uint8_t TRACE_ECHO = 8;  // the first bit of the answer was read back from the wires

struct Trace {
  static constexpr uint32_t SIZE = 64;
  std::atomic<uint32_t> count{0};
  TraceEntry entries[SIZE];
};

// The only state both cores touch.
struct Shared {
  ReportSlot reports[REPORT_ENDPOINTS];
  std::atomic<bool> flush{false};
  std::atomic<bool> configured{false};
  std::atomic<uint32_t> leds{0};
  std::atomic<uint32_t> packets{0};
  std::atomic<uint32_t> keep_alives{0};
  std::atomic<uint32_t> errors{0};
  std::atomic<uint32_t> resets{0};
#ifdef USE_HID_DEVICE_TRACE
  Trace trace;
#endif
};

template<typename Io> class LowSpeedDevice {
 public:
  LowSpeedDevice(Io &io, Shared &shared, const DescriptorSet &descriptors, uint32_t cycles_per_bit)
      : io_(io), shared_(shared), desc_(descriptors), bit_(cycles_per_bit), half_(cycles_per_bit / 2) {}

  // More packets of the same transaction follow within a few bit times.
  USB_INLINE bool busy() const { return expect_ != Expect::TOKEN || awaiting_ack_ != NO_ENDPOINT; }

  // For chips that only look at the bus when a packet starts: call when a bus reset was seen.
  void on_bus_reset() { bus_reset_(); }

  // Handles at most one packet or bus reset; returns after a short while when the bus is idle.
  USB_INLINE void poll() {
    if (awaiting_ack_ == NO_ENDPOINT && shared_.flush.load(std::memory_order_acquire)) {
      for (auto &slot : shared_.reports)
        slot.full.store(false, std::memory_order_release);
      shared_.flush.store(false, std::memory_order_release);
    }
    for (int i = 0; i < IDLE_READS; i++) {
      if constexpr (!Io::MISSES_RESETS) {
        // Leaves the peripheral bus free between reads. A third of a bit is soon enough to catch the
        // start of a packet.
        const uint32_t start = io_.now();
        while (io_.now() - start < bit_ * 3 / 8) {
        }
      }
      const uint32_t line = io_.lines();
      if (line == K) {
        reply_pid_ = 0;
        was_reset_ = false;
#ifdef USE_HID_DEVICE_TRACE
        reply_at_ = 0;
        echo_ = false;
#endif
        if (receive_()) {
          bump_(shared_.packets);
          handle_packet_();
          trace_(false);
        } else {
          if (!was_reset_)
            bump_(shared_.errors);
          trace_(true);
          expect_ = Expect::TOKEN;
          awaiting_ack_ = NO_ENDPOINT;
        }
        return;
      }
      if (line == SE0) {
        bump_(shared_.keep_alives);
        wait_se0_end_(io_.now());
        return;
      }
    }
  }

 private:
  enum class Expect : uint8_t { TOKEN, SETUP_DATA, OUT_DATA };

  static constexpr int IDLE_READS = 64;
  static constexpr uint32_t RESET_SILENCE_BITS = 22500;  // 15 ms; hosts poll every 8 ms
  static constexpr uint8_t NO_ENDPOINT = 0xFF;
  static constexpr int MAX_PACKET_BITS = 130;  // sync + PID + 8 data + CRC16 with worst-case stuffing
  static constexpr uint32_t CRC16_POLYNOMIAL = 0xA001;
  static constexpr uint32_t CRC5_POLYNOMIAL = 0x14;
  static constexpr uint32_t CRC16_RESIDUE = 0xB001;
  static constexpr uint32_t CRC5_RESIDUE = 0x06;

  USB_INLINE void trace_([[maybe_unused]] bool error) {
#ifdef USE_HID_DEVICE_TRACE
    Trace &trace = shared_.trace;
    const uint32_t count = trace.count.load(std::memory_order_relaxed);
    if (count >= Trace::SIZE)
      return;
    TraceEntry &entry = trace.entries[count];
    entry.time = error ? io_.now() : eop_;
    entry.size = static_cast<uint8_t>(rx_size_);
    entry.flags = static_cast<uint8_t>((error ? TRACE_ERROR : 0) | (crc16_ok_ ? TRACE_CRC16 : 0) |
                                       (crc5_ok_ ? TRACE_CRC5 : 0) | (echo_ ? TRACE_ECHO : 0));
    entry.reply = reply_pid_;
    entry.bits = static_cast<uint8_t>(trace_bits_);
    entry.reply_at = static_cast<int16_t>(reply_at_);
    for (uint32_t i = 0; i < sizeof(entry.data); i++)
      entry.data[i] = rx_[i];
    trace.count.store(count + 1, std::memory_order_release);
#endif
  }

  // Single writer, so no read-modify-write instruction is needed.
  static USB_INLINE void bump_(std::atomic<uint32_t> &counter) {
    counter.store(counter.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  }

  // Returns true when the SE0 was long enough to be a bus reset. A low-speed keep-alive is 2 bits.
  USB_INLINE bool wait_se0_end_(uint32_t start) {
    while (io_.lines() == SE0) {
      if (io_.now() - start > bit_ * 16) {
        bus_reset_();
        // Inside an interrupt nothing may wait for the host, which can stay silent for good.
        // Without a computer this lasts for good, so leave the peripheral bus free between reads.
        while (!Io::MISSES_RESETS && io_.lines() == SE0) {
          const uint32_t since = io_.now();
          while (io_.now() - since < bit_ * 3 / 8) {
          }
        }
        return true;
      }
    }
    return false;
  }

  USB_INLINE void bus_reset_() {
    if (address_ != 0 || configuration_ != 0)
      bump_(shared_.resets);
    was_reset_ = true;
    address_ = 0;
    pending_address_ = 0;
    ep0_ready_ = false;
    ep0_stalled_ = false;
    expect_ = Expect::TOKEN;
    awaiting_ack_ = NO_ENDPOINT;
    boot_protocol_[0] = boot_protocol_[1] = false;
    set_configuration_(0);
  }

  USB_INLINE void set_configuration_(uint8_t value) {
    configuration_ = value;
    for (size_t i = 0; i < REPORT_ENDPOINTS; i++) {
      toggle_[i] = false;
      halted_[i] = false;
      shared_.reports[i].full.store(false, std::memory_order_release);
    }
    shared_.configured.store(value != 0, std::memory_order_release);
  }

  // --- receiver ---

  // Called right after the first K of a sync pattern was seen. On success rx_ holds PID, payload and CRC,
  // and eop_ is the time the bus returned to J.
  //
  // Works from edge to edge: an edge is a 0, and every further bit time without one is a 1. A 0 is known
  // at its beginning and a 1 before its middle, so handling a bit may take nearly a whole bit time.
  USB_INLINE bool receive_() {
    uint32_t edge = io_.now();
    // Edges are seen late, never early, so 1.3 bit times without one are enough to tell a 1. Over the
    // longest run of 1s that leaves room for a clock that is 1.5 % off.
    const uint32_t margin = bit_ * 5 >> 4;
    const uint32_t first_one = bit_ + margin;
    // An edge seen this long after the time for a 1 is the next one: the 1 before it went by unseen,
    // because handling the previous bit took long. It is handed out first, and the edge after it.
    const auto overdue = static_cast<int32_t>(bit_ * 9 >> 4);
    uint32_t next_one = edge + first_one;
    bool pending = false;
    uint32_t pending_time = 0;
    uint32_t line = K;
    uint32_t zeros = 1;
    uint32_t ones = 0;
    uint32_t bits = 0;
    uint32_t shift = 0;
    // One CRC at a time: the PID says which.
    uint32_t crc = 0;
    uint32_t polynomial = 0;
    bool synced = false;
    rx_size_ = 0;
    crc16_ok_ = crc5_ok_ = false;

    for (int count = 0; count < MAX_PACKET_BITS; count++) {
#ifdef USE_HID_DEVICE_TRACE
      trace_bits_ = static_cast<uint32_t>(count);
#endif
      if constexpr (requires { io_.spend_bit(); })
        io_.spend_bit();  // the simulated clock of the tests
      uint32_t bit = 0;
      bool crossing = false;
      uint32_t crossing_since = 0;
      while (true) {
        const uint32_t now_line = pending ? line ^ 3 : io_.lines();
        const uint32_t time = pending ? pending_time : io_.now();
        if (now_line == J || now_line == K) {
          crossing = false;
          if (now_line != line) {
            if (time - edge < half_ - half_ / 4)
              continue;  // still the same edge
            if (static_cast<int32_t>(time - next_one) >= overdue) {
              pending = true;
              pending_time = time;
              next_one += bit_;
              bit = 1;
              break;
            }
            pending = false;
            line = now_line;
            // Never seen early, but often late: trust the expected time more than a late sighting, and
            // follow it only slowly, as far as the clocks differ.
            const uint32_t expected = next_one - margin;
            const auto late = static_cast<int32_t>(time - expected);
            edge = late > 0 ? expected + (static_cast<uint32_t>(late) >> 3) : time;
            next_one = edge + first_one;
            bit = 0;
            break;
          }
          if (static_cast<int32_t>(time - next_one) >= 0) {
            next_one += bit_;
            bit = 1;
            break;
          }
          continue;
        }
        // While the lines change places both are low, or both high, for up to 300 ns. Only a longer SE0
        // is the end of the packet, which lasts two bits.
        if (!crossing) {
          crossing = true;
          crossing_since = time;
          // A 1 that was missed because the bit before took long; just an edge would not be this late.
          if (static_cast<int32_t>(time - next_one) >= overdue) {
            next_one += bit_;
            bit = 1;
            break;
          }
        } else if (now_line == SE0 && time - crossing_since >= half_) {
          if (wait_se0_end_(time))
            return false;
          eop_ = io_.now();
          crc16_ok_ = polynomial == CRC16_POLYNOMIAL && crc == CRC16_RESIDUE;
          crc5_ok_ = polynomial == CRC5_POLYNOMIAL && crc == CRC5_RESIDUE;
          return synced && rx_size_ > 0 && bits == 0 && pid_valid_(rx_[0]);
        }
      }
      if (!synced) {
        if (bit == 0) {
          zeros++;
        } else if (zeros >= 2) {
          synced = true;
          ones = 1;
        } else {
          break;
        }
        continue;
      }
      if (ones == 6) {
        if (bit != 0)
          break;
        ones = 0;
        continue;
      }
      ones = bit != 0 ? ones + 1 : 0;
      crc = (crc >> 1) ^ (((crc ^ bit) & 1) != 0 ? polynomial : 0);
      shift = (shift >> 1) | (bit << 7);
      if (++bits == 8) {
        if (rx_size_ == sizeof(rx_))
          break;
        rx_[rx_size_] = static_cast<uint8_t>(shift);
        if (rx_size_++ == 0) {
          const bool data = (shift & 3) == 3;  // DATA0 and DATA1
          polynomial = data ? CRC16_POLYNOMIAL : CRC5_POLYNOMIAL;
          crc = data ? 0xFFFF : 0x1F;
        }
        bits = 0;
      }
    }
    skip_packet_();
    return false;
  }

  // After an unreadable bit: do not take the rest of the packet for a new one.
  USB_INLINE void skip_packet_() {
    const uint32_t start = io_.now();
    uint32_t since = start;
    uint32_t line = SE1;
    while (io_.now() - start < bit_ * MAX_PACKET_BITS) {
      const uint32_t now_line = io_.lines();
      const uint32_t time = io_.now();
      if (now_line != line) {
        line = now_line;
        since = time;
      } else if (line == SE0 && time - since >= half_) {
        wait_se0_end_(since);
        return;
      } else if (line == J && time - since >= bit_ * 8) {
        return;  // no packet has eight equal bits in a row
      }
    }
  }

  static USB_INLINE bool pid_valid_(uint8_t pid) { return ((pid ^ (pid >> 4)) & 0x0F) == 0x0F; }

  // --- transmitter ---

  USB_INLINE void put_bit_(uint32_t bit) {
    if (bit == 0)
      tx_line_ ^= 3;
    while (static_cast<int32_t>(io_.now() - tx_next_) < 0) {
    }
    io_.write(tx_line_);
    tx_next_ += bit_;
  }

  USB_INLINE void put_byte_(uint32_t value) {
    for (int i = 0; i < 8; i++) {
      const uint32_t bit = (value >> i) & 1;
      put_bit_(bit);
      tx_ones_ = bit != 0 ? tx_ones_ + 1 : 0;
      if (tx_ones_ == 6) {
        put_bit_(0);
        tx_ones_ = 0;
      }
    }
  }

  USB_INLINE void send_(uint32_t pid, const uint8_t *data, uint32_t size, bool has_data) {
    // A device has to answer 2 to 6.5 bit times after the end of the packet.
    tx_next_ = eop_ + bit_ * 2 + half_;
    tx_line_ = J;
    tx_ones_ = 0;
    io_.write(J);
    io_.drive();
    // Too late for that moment: start now, but keep every bit at its full length.
    const uint32_t now = io_.now();
    if (static_cast<int32_t>(now - tx_next_) > 0)
      tx_next_ = now;
#ifdef USE_HID_DEVICE_TRACE
    reply_pid_ = static_cast<uint8_t>(pid);
    reply_at_ = tx_next_ - eop_;
    put_bit_(0);
    while (static_cast<int32_t>(io_.now() - (tx_next_ - half_)) < 0) {
    }
    echo_ = io_.lines() == K;
    for (int i = 1; i < 8; i++)
      put_bit_(i == 7 ? 1 : 0);
    tx_ones_ = 1;
#else
    put_byte_(0x80);
#endif
    put_byte_(pid);
    if (has_data) {
      uint32_t crc = 0xFFFF;
      for (uint32_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++)
          crc = (crc >> 1) ^ ((crc & 1) != 0 ? 0xA001 : 0);
        put_byte_(data[i]);
      }
      crc = ~crc;
      put_byte_(crc & 0xFF);
      put_byte_((crc >> 8) & 0xFF);
    }
    for (int i = 0; i < 3; i++) {
      while (static_cast<int32_t>(io_.now() - tx_next_) < 0) {
      }
      io_.write(i < 2 ? static_cast<uint32_t>(SE0) : static_cast<uint32_t>(J));
      tx_next_ += bit_;
    }
    while (static_cast<int32_t>(io_.now() - tx_next_) < 0) {
    }
    io_.release();
  }

  USB_INLINE void handshake_(uint8_t pid) { send_(pid, nullptr, 0, false); }

  // --- transactions ---

  USB_INLINE void handle_packet_() {
    const uint8_t pid = rx_[0];
    if (pid == PID_IN || pid == PID_OUT || pid == PID_SETUP) {
      expect_ = Expect::TOKEN;
      awaiting_ack_ = NO_ENDPOINT;
      if (rx_size_ != 3 || !crc5_ok_) {
        bump_(shared_.errors);
        return;
      }
      const uint8_t address = rx_[1] & 0x7F;
      // The ACK that ends SET_ADDRESS was not readable, but the computer already uses the new address.
      if (pending_address_ != 0 && address == pending_address_) {
        address_ = pending_address_;
        pending_address_ = 0;
        ep0_ready_ = false;
      }
      const auto endpoint = static_cast<uint8_t>((rx_[1] >> 7) | ((rx_[2] & 0x07) << 1));
      if constexpr (Io::MISSES_RESETS) {
        // Setup for address 0 after a silence longer than any polling interval: the bus was reset
        // without anyone looking. A device next to us may be set up too, but we are polled then.
        const uint32_t now = io_.now();
        if (address == 0 && address_ != 0 && pid == PID_SETUP && now - last_token_ > bit_ * RESET_SILENCE_BITS)
          bus_reset_();
        if (address == address_)
          last_token_ = now;
      }
      if (address == address_)
        handle_token_(pid, endpoint);
      return;
    }
    if (pid == PID_DATA0 || pid == PID_DATA1) {
      const Expect expected = expect_;
      expect_ = Expect::TOKEN;
      if (rx_size_ < 3 || !crc16_ok_) {
        bump_(shared_.errors);
      } else if (expected != Expect::TOKEN) {
        handle_data_(expected);
      }
      return;
    }
    if (pid == PID_ACK && awaiting_ack_ != NO_ENDPOINT)
      handle_ack_(awaiting_ack_);
    awaiting_ack_ = NO_ENDPOINT;
  }

  USB_INLINE void handle_token_(uint8_t pid, uint8_t endpoint) {
    if (pid != PID_IN) {
      if (endpoint == 0)
        expect_ = pid == PID_SETUP ? Expect::SETUP_DATA : Expect::OUT_DATA;
      return;
    }
    uint32_t reply = PID_NAK;
    const uint8_t *data = nullptr;
    uint32_t size = 0;
    if (endpoint == 0) {
      if (ep0_stalled_) {
        reply = PID_STALL;
      } else if (ep0_ready_) {
        reply = ep0_toggle_ ? PID_DATA1 : PID_DATA0;
        data = ep0_data_;
        size = ep0_left_ < MAX_PAYLOAD ? ep0_left_ : MAX_PAYLOAD;
        ep0_chunk_ = size;
      }
    } else if (endpoint <= desc_.interfaces && configuration_ != 0) {
      const size_t index = endpoint - 1U;
      ReportSlot &slot = shared_.reports[index];
      if (halted_[index]) {
        reply = PID_STALL;
      } else if (slot.full.load(std::memory_order_acquire)) {
        reply = toggle_[index] ? PID_DATA1 : PID_DATA0;
        data = slot.data;
        size = slot.size;
        // A boot-protocol mouse report has no wheel byte.
        if (desc_.protocol[index] == 2 && boot_protocol_[index] && size > 3)
          size = 3;
      }
    } else {
      return;
    }
    const bool has_data = reply == PID_DATA0 || reply == PID_DATA1;
    send_(reply, data, size, has_data);
    if (has_data)
      awaiting_ack_ = endpoint;
  }

  USB_INLINE void handle_ack_(uint8_t endpoint) {
    if (endpoint != 0) {
      toggle_[endpoint - 1] = !toggle_[endpoint - 1];
      shared_.reports[endpoint - 1].full.store(false, std::memory_order_release);
      return;
    }
    ep0_data_ += ep0_chunk_;
    ep0_left_ -= ep0_chunk_;
    ep0_toggle_ = !ep0_toggle_;
    if (ep0_left_ == 0) {
      ep0_ready_ = ep0_zero_packet_;
      ep0_zero_packet_ = false;
    }
    if (pending_address_ != 0) {
      address_ = pending_address_;
      pending_address_ = 0;
    }
  }

  USB_INLINE void handle_data_(Expect expected) {
    const uint32_t payload = rx_size_ - 3U;
    if (expected == Expect::SETUP_DATA) {
      if (payload != MAX_PAYLOAD || rx_[0] != PID_DATA0)
        return;
      handshake_(PID_ACK);
      handle_setup_();
      return;
    }
    if (ep0_stalled_) {
      handshake_(PID_STALL);
      return;
    }
    handshake_(PID_ACK);
    if (payload == 0) {
      ep0_ready_ = false;  // status stage of a control read
    } else if (led_report_) {
      shared_.leds.store(rx_[1], std::memory_order_relaxed);
      led_report_ = false;
    }
  }

  // --- control requests ---

  USB_INLINE void reply_(const uint8_t *data, uint32_t size, uint32_t requested) {
    ep0_data_ = data;
    ep0_left_ = size < requested ? size : requested;
    ep0_zero_packet_ = size < requested && size != 0 && size % MAX_PAYLOAD == 0;
    ep0_ready_ = true;
  }

  USB_INLINE void reply_descriptor_(const Descriptor &descriptor, uint32_t requested) {
    reply_(descriptor.data, descriptor.size, requested);
  }

  USB_INLINE void handle_setup_() {
    const uint8_t type = rx_[1];
    const uint8_t request = rx_[2];
    const uint8_t value_low = rx_[3];
    const uint8_t value_high = rx_[4];
    const uint8_t index = rx_[5];
    const uint32_t length = rx_[7] | (static_cast<uint32_t>(rx_[8]) << 8);

    ep0_toggle_ = true;
    ep0_stalled_ = false;
    ep0_ready_ = false;
    ep0_zero_packet_ = false;
    led_report_ = false;
    pending_address_ = 0;

    bool handled = false;
    if ((type & 0x60) == 0x00) {
      handled = standard_request_(type, request, value_low, value_high, index, length);
    } else if ((type & 0x7F) == 0x21 && index < desc_.interfaces) {
      handled = hid_request_(request, value_low, index, length);
    }
    if (!handled)
      ep0_stalled_ = true;
  }

  USB_INLINE bool standard_request_(uint8_t type, uint8_t request, uint8_t value_low, uint8_t value_high,
                                    uint8_t index, uint32_t length) {
    const uint8_t endpoint = index & 0x0F;
    const bool to_report_endpoint =
        (type & 0x1F) == 2 && (index & 0x80) != 0 && endpoint >= 1 && endpoint <= desc_.interfaces;
    if (request == 0x00) {  // GET_STATUS
      small_[0] = to_report_endpoint && halted_[endpoint - 1] ? 1 : 0;
      small_[1] = 0;
      reply_(small_, 2, length);
      return true;
    }
    if (request == 0x01 || request == 0x03) {  // CLEAR_FEATURE, SET_FEATURE
      if (to_report_endpoint && value_low == 0) {
        halted_[endpoint - 1] = request == 0x03;
        toggle_[endpoint - 1] = false;
      }
      reply_(small_, 0, 0);
      return true;
    }
    if (request == 0x05) {  // SET_ADDRESS, effective once the status stage is acknowledged
      pending_address_ = value_low & 0x7F;
      reply_(small_, 0, 0);
      return true;
    }
    if (request == 0x06)
      return get_descriptor_(type, value_low, value_high, index, length);
    if (request == 0x08) {  // GET_CONFIGURATION
      small_[0] = configuration_;
      reply_(small_, 1, length);
      return true;
    }
    if (request == 0x09) {  // SET_CONFIGURATION
      if (value_low > 1)
        return false;
      set_configuration_(value_low);
      reply_(small_, 0, 0);
      return true;
    }
    if (request == 0x0A) {  // GET_INTERFACE
      small_[0] = 0;
      reply_(small_, 1, length);
      return true;
    }
    if (request == 0x0B && value_low == 0) {  // SET_INTERFACE
      reply_(small_, 0, 0);
      return true;
    }
    return false;
  }

  USB_INLINE bool get_descriptor_(uint8_t type, uint8_t number, uint8_t kind, uint8_t index, uint32_t length) {
    if ((type & 0x1F) == 1) {
      if (index >= desc_.interfaces)
        return false;
      if (kind == 0x21) {
        reply_descriptor_(desc_.hid[index], length);
        return true;
      }
      if (kind == 0x22) {
        reply_descriptor_(desc_.report[index], length);
        return true;
      }
      return false;
    }
    if (kind == 1) {
      reply_descriptor_(desc_.device, length);
      return true;
    }
    if (kind == 2 && number == 0) {
      reply_descriptor_(desc_.config, length);
      return true;
    }
    if (kind == 3 && number < 4 && desc_.strings[number].size != 0) {
      reply_descriptor_(desc_.strings[number], length);
      return true;
    }
    return false;
  }

  USB_INLINE bool hid_request_(uint8_t request, uint8_t value_low, uint8_t index, uint32_t length) {
    if (request == 0x01) {  // GET_REPORT: nothing pressed, not moving
      for (auto &byte : small_)
        byte = 0;
      if (desc_.protocol[index] == 0)
        small_[0] = value_low;  // report id
      reply_(small_, desc_.protocol[index] != 2 ? 8 : (boot_protocol_[index] ? 3 : 4), length);
      return true;
    }
    if (request == 0x02 || request == 0x03) {  // GET_IDLE, GET_PROTOCOL
      small_[0] = request == 0x03 && !boot_protocol_[index] ? 1 : 0;
      reply_(small_, 1, length);
      return true;
    }
    if (request == 0x09) {  // SET_REPORT carries the keyboard LEDs
      led_report_ = desc_.protocol[index] == 1 && length > 0;
      reply_(small_, 0, 0);
      return true;
    }
    if (request == 0x0A) {  // SET_IDLE: reports are sent on change only, which is what hosts ask for
      reply_(small_, 0, 0);
      return true;
    }
    if (request == 0x0B) {  // SET_PROTOCOL
      boot_protocol_[index] = value_low == 0;
      reply_(small_, 0, 0);
      return true;
    }
    return false;
  }

  Io &io_;
  Shared &shared_;
  const DescriptorSet &desc_;
  const uint32_t bit_;
  const uint32_t half_;

  uint8_t rx_[11]{};
  uint32_t rx_size_{0};
  bool crc16_ok_{false};
  bool crc5_ok_{false};
  uint32_t eop_{0};

  uint32_t tx_line_{J};
  uint32_t tx_next_{0};
  uint32_t tx_ones_{0};
  uint8_t reply_pid_{0};
#ifdef USE_HID_DEVICE_TRACE
  uint32_t trace_bits_{0};
  uint32_t reply_at_{0};
  bool echo_{false};
#endif

  uint8_t address_{0};
  uint32_t last_token_{0};
  bool was_reset_{false};  // a packet was cut off by a bus reset, which is no receive error
  uint8_t pending_address_{0};
  uint8_t configuration_{0};
  Expect expect_{Expect::TOKEN};
  uint8_t awaiting_ack_{NO_ENDPOINT};

  const uint8_t *ep0_data_{nullptr};
  uint32_t ep0_left_{0};
  uint32_t ep0_chunk_{0};
  bool ep0_toggle_{false};
  bool ep0_ready_{false};
  bool ep0_stalled_{false};
  bool ep0_zero_packet_{false};
  bool led_report_{false};
  uint8_t small_[MAX_PAYLOAD]{};

  bool toggle_[REPORT_ENDPOINTS]{};
  bool halted_[REPORT_ENDPOINTS]{};
  bool boot_protocol_[REPORT_ENDPOINTS]{};
};

}  // namespace esphome::hid_device::soft_usb
