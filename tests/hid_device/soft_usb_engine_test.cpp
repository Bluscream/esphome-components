// Runs the device engine against a simulated low-speed host at line level: every bit, CRC, stuffed bit
// and end-of-packet goes over a simulated D+/D- pair, and the host checks the answer timing.
#include "../../components/hid_device/soft_usb_engine.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

#include "test_descriptors.h"
#include "check.h"

using namespace esphome::hid_device::soft_usb;
using Bytes = std::vector<uint8_t>;

namespace {

constexpr double DEVICE_BIT = 160;          // ESP32: 240 MHz / 1.5 Mbit/s
constexpr double ESP8266_BIT = 160.0 / 1.5;  // ESP8266: not a whole number of cycles

struct Timing {
  uint32_t read_cost;  // cycles of one GPIO read
  double host_bit;     // host bit length in device cycles
  double edge_jitter;  // peak, in device cycles
  uint32_t start = 0;  // initial clock value, to cover the 32-bit wrap
  uint32_t reply_cost = 0;  // cycles of computation before an answer starts
  double crossing = 6;      // how long both lines are low when they change places
  uint32_t bit_cost = 0;    // cycles of computation for every received bit
  uint32_t bit_delay = 0;   // up to this many more, at random: the other core uses the same memory
};

struct Edge {
  double at;
  uint32_t line;
};

template<bool MissesResets> class SimIo {
 public:
  static constexpr bool MISSES_RESETS = MissesResets;

  explicit SimIo(const Timing &timing) : timing_(timing) {}

  void change_timing(const Timing &timing) { timing_ = timing; }

  uint32_t now() {
    time_ += 2;
    return static_cast<uint32_t>(time_) + timing_.start;
  }
  uint32_t lines() {
    time_ += timing_.read_cost;
    return line_at(static_cast<double>(time_));
  }
  void write(uint32_t line) {
    time_ += 4;
    level_ = line;
    if (driving_)
      record();
  }
  void wait() { time_ += timing_.read_cost; }
  void spend_bit() {
    time_ += timing_.bit_cost;
    if (timing_.bit_delay != 0)
      time_ += random_() % (timing_.bit_delay + 1);
  }
  void drive() {
    time_ += timing_.reply_cost;
    CHECK(static_cast<double>(time_) > host_end);  // both sides driving would be a bus fight
    time_ += 4;
    driving_ = true;
    record();
  }
  void release() {
    time_ += 4;
    driving_ = false;
    sent_end = static_cast<double>(time_);
  }

  double time() const { return static_cast<double>(time_); }

  std::vector<Edge> host;  // line changes made by the host, in time order
  double host_end = 0;
  std::vector<Edge> sent;  // line changes made by the device in its last packet
  double sent_end = 0;

 private:
  uint32_t line_at(double time) {
    while (cursor_ < host.size() && host[cursor_].at <= time)
      current_ = host[cursor_++].line;
    return current_;
  }
  void record() { sent.push_back({static_cast<double>(time_), level_}); }

  Timing timing_;
  uint64_t time_ = 0;
  uint32_t level_ = J;
  bool driving_ = false;
  size_t cursor_ = 0;
  uint32_t current_ = J;
  std::mt19937 random_{3};
};

uint32_t crc16(const Bytes &data) {
  uint32_t crc = 0xFFFF;
  for (const uint8_t byte : data) {
    crc ^= byte;
    for (int i = 0; i < 8; i++)
      crc = (crc >> 1) ^ ((crc & 1) != 0 ? 0xA001U : 0U);
  }
  return ~crc & 0xFFFF;
}

uint32_t crc5(uint32_t bits11) {
  uint32_t crc = 0x1F;
  for (int i = 0; i < 11; i++)
    crc = (crc >> 1) ^ ((((bits11 >> i) ^ crc) & 1) != 0 ? 0x14U : 0U);
  return ~crc & 0x1F;
}

struct Reply {
  uint8_t pid = 0;  // 0: no answer
  Bytes payload;
};

DescriptorSet indexed(DescriptorSet set) {
  index_config(set);
  return set;
}

template<bool MissesResets = false> class HostOf {
 public:
  explicit HostOf(const Timing &timing, const DescriptorSet &set = KEYBOARD_MOUSE, double device_bit = DEVICE_BIT)
      : timing_(timing),
        io_(timing),
        set_(indexed(set)),
        device_(io_, shared, set_, static_cast<uint32_t>(device_bit + 0.5)) {
    idle(20);
  }

  void change_timing(const Timing &timing) {
    timing_ = timing;
    io_.change_timing(timing);
  }

  // Both lines low for good; returns only if the engine does not wait for the host.
  void power_off() {
    io_.host.push_back({io_.time() + 10, SE0});
    for (int i = 0; i < 10; i++)
      device_.poll();
  }

  // Time passes without the engine looking at the bus, as between two interrupts of an ESP8266.
  void unwatched_reset() {
    while (io_.time() < io_.host_end + 30000 * timing_.host_bit)
      io_.wait();
    address = 0;
  }

  void idle(double bits) {
    const double until = io_.time() + bits * timing_.host_bit;
    while (io_.time() < until)
      device_.poll();
  }

  void se0(double bits) {
    const double start = io_.time() + 10;
    io_.host.push_back({start, SE0});
    io_.host_end = start + bits * timing_.host_bit;
    io_.host.push_back({io_.host_end, J});
    idle(bits + 10);
  }

  void bus_reset() {
    se0(15000);
    address = 0;
  }

  void noise(std::mt19937 &random) {
    double at = io_.time() + 10;
    for (int i = 0; i < 400; i++) {
      at += static_cast<double>(random() % 500 + 1);
      io_.host.push_back({at, static_cast<uint32_t>(random() % 4)});
    }
    io_.host_end = at + 10;
    io_.host.push_back({io_.host_end, J});
    while (io_.time() < io_.host_end + 100)
      device_.poll();
  }

  static Bytes token(uint8_t pid, uint32_t address, uint32_t endpoint) {
    const uint32_t bits = address | (endpoint << 7);
    const uint32_t all = bits | (crc5(bits) << 11);
    return {pid, static_cast<uint8_t>(all), static_cast<uint8_t>(all >> 8)};
  }

  static Bytes data(uint8_t pid, const Bytes &payload) {
    Bytes packet{pid};
    packet.insert(packet.end(), payload.begin(), payload.end());
    const uint32_t crc = crc16(payload);
    packet.push_back(static_cast<uint8_t>(crc));
    packet.push_back(static_cast<uint8_t>(crc >> 8));
    return packet;
  }

  // Sends packets 3 bit times apart and returns the answer to the last one.
  Reply exchange(const std::vector<Bytes> &packets) {
    io_.sent.clear();
    double at = std::max(io_.time(), io_.sent_end) + 2 * timing_.host_bit;
    for (const auto &packet : packets) {
      at = transmit(packet, at) + 3 * timing_.host_bit;
    }
    // A host gives up 16 to 18 bit times after its packet.
    while (io_.time() < io_.host_end + 18 * timing_.host_bit) {
      device_.poll();
      if (!io_.sent.empty())
        return decode();
    }
    return {};
  }

  Reply in(uint32_t endpoint, bool acknowledge = true) {
    const Reply reply = exchange({token(PID_IN, address, endpoint)});
    if (acknowledge && (reply.pid == PID_DATA0 || reply.pid == PID_DATA1)) {
      CHECK(exchange({{PID_ACK}}).pid == 0);
    }
    return reply;
  }

  Reply setup(const Bytes &request) {
    return exchange({token(PID_SETUP, address, 0), data(PID_DATA0, request)});
  }

  // Control read. Returns nothing on STALL.
  std::unique_ptr<Bytes> control_read(const Bytes &request) {
    CHECK(setup(request).pid == PID_ACK);
    const size_t wanted = request[6] | (static_cast<size_t>(request[7]) << 8);
    auto result = std::make_unique<Bytes>();
    uint8_t expected = PID_DATA1;
    while (result->size() < wanted) {
      const Reply reply = in(0);
      if (reply.pid == PID_STALL)
        return nullptr;
      CHECK(reply.pid == expected);
      expected = expected == PID_DATA1 ? PID_DATA0 : PID_DATA1;
      result->insert(result->end(), reply.payload.begin(), reply.payload.end());
      if (reply.payload.size() < 8)
        break;
    }
    CHECK(exchange({token(PID_OUT, address, 0), data(PID_DATA1, {})}).pid == PID_ACK);
    return result;
  }

  bool control_write(const Bytes &request, const Bytes &payload = {}) {
    CHECK(setup(request).pid == PID_ACK);
    if (!payload.empty())
      CHECK(exchange({token(PID_OUT, address, 0), data(PID_DATA1, payload)}).pid == PID_ACK);
    const Reply status = in(0);
    if (status.pid == PID_STALL)
      return false;
    CHECK(status.pid == PID_DATA1);
    CHECK(status.payload.empty());
    return true;
  }

  void enumerate() {
    bus_reset();
    const auto first = control_read({0x80, 6, 0, 1, 0, 0, 64, 0});
    CHECK(first != nullptr);
    CHECK(first->size() == 18);
    CHECK((*first)[7] == 8);
    CHECK(control_write({0x00, 5, 42, 0, 0, 0, 0, 0}));
    address = 42;
    CHECK(control_read({0x80, 6, 0, 1, 0, 0, 18, 0})->size() == 18);
    CHECK(control_read({0x80, 6, 0, 2, 0, 0, 9, 0})->size() == 9);
    const auto size = static_cast<uint8_t>(set_.config.size);
    const auto config = control_read({0x80, 6, 0, 2, 0, 0, size, 0});
    CHECK(config->size() == size);
    CHECK((*config)[2] == size);
    CHECK(control_write({0x00, 9, 1, 0, 0, 0, 0, 0}));
    CHECK(shared.configured);
  }

  Shared shared;
  uint32_t address = 0;
  double earliest_reply = 1e9;
  double latest_reply = 0;

 private:
  double transmit(const Bytes &packet, double at) {
    std::vector<int> bits{0, 0, 0, 0, 0, 0, 0, 1};
    int ones = 1;
    for (const uint8_t byte : packet) {
      for (int i = 0; i < 8; i++) {
        const int bit = (byte >> i) & 1;
        bits.push_back(bit);
        ones = bit != 0 ? ones + 1 : 0;
        if (ones == 6) {
          bits.push_back(0);
          ones = 0;
        }
      }
    }
    uint32_t line = J;
    for (const int bit : bits) {
      if (bit == 0) {
        line ^= 3;
        const double edge = at + jitter();
        // Real edges cross over: both lines are briefly low.
        io_.host.push_back({edge, SE0});
        io_.host.push_back({edge + timing_.crossing, line});
      }
      at += timing_.host_bit;
    }
    io_.host.push_back({at, SE0});
    at += 2 * timing_.host_bit;
    io_.host.push_back({at, J});
    io_.host_end = at;
    return at;
  }

  double jitter() {
    return timing_.edge_jitter * (static_cast<double>(random_() % 2001) / 1000.0 - 1.0);
  }

  Reply decode() {
    const auto &sent = io_.sent;
    const auto line_at = [&sent](double time) {
      uint32_t line = J;
      for (const auto &edge : sent) {
        if (edge.at <= time)
          line = edge.line;
      }
      return line;
    };
    const auto first = std::find_if(sent.begin(), sent.end(), [](const Edge &edge) { return edge.line == K; });
    CHECK(first != sent.end());
    const double delay = (first->at - io_.host_end) / timing_.host_bit;
    earliest_reply = std::min(earliest_reply, delay);
    latest_reply = std::max(latest_reply, delay);

    double at = first->at + timing_.host_bit / 2;
    uint32_t previous = J;
    std::vector<int> bits;
    int ones = 0;
    for (uint32_t line = line_at(at); line != SE0; at += timing_.host_bit, line = line_at(at)) {
      CHECK(at < io_.sent_end);
      // Follow the device clock from edge to edge, as a real receiver does.
      for (const auto &edge : sent) {
        if (edge.at <= at && edge.at > at - timing_.host_bit * 0.9)
          at = edge.at + timing_.host_bit / 2;
      }
      const int bit = line == previous ? 1 : 0;
      previous = line;
      if (ones == 6) {
        CHECK(bit == 0);
        ones = 0;
        continue;
      }
      ones = bit != 0 ? ones + 1 : 0;
      bits.push_back(bit);
    }
    CHECK(line_at(at + timing_.host_bit) == SE0);
    CHECK(line_at(at + 2 * timing_.host_bit) == J);
    CHECK(bits.size() >= 16 && bits.size() % 8 == 0);
    Bytes packet;
    for (size_t i = 0; i < bits.size(); i += 8) {
      int byte = 0;
      for (size_t bit = 0; bit < 8; bit++)
        byte |= bits[i + bit] << bit;
      packet.push_back(static_cast<uint8_t>(byte));
    }
    CHECK(packet[0] == 0x80);
    Reply reply{packet[1], {}};
    if (reply.pid == PID_DATA0 || reply.pid == PID_DATA1) {
      CHECK(packet.size() >= 4);
      reply.payload.assign(packet.begin() + 2, packet.end() - 2);
      CHECK(data(reply.pid, reply.payload) == Bytes(packet.begin() + 1, packet.end()));
    } else {
      CHECK(packet.size() == 2);
    }
    return reply;
  }

  Timing timing_;
  SimIo<MissesResets> io_;
  DescriptorSet set_;
  LowSpeedDevice<SimIo<MissesResets>> device_;
  std::mt19937 random_{1};
};

using Host = HostOf<>;

template<typename AnyHost> void queue(AnyHost &host, size_t index, const Bytes &report) {
  auto &slot = host.shared.reports[index];
  CHECK(!slot.full);
  slot.size = static_cast<uint8_t>(report.size());
  std::copy(report.begin(), report.end(), slot.data);
  slot.full = true;
}

void test_enumeration_at(const Timing &timing, double device_bit = DEVICE_BIT) {
  Host host(timing, KEYBOARD_MOUSE, device_bit);
  host.enumerate();
  for (uint8_t i = 0; i < 2; i++) {
    const auto size = static_cast<uint8_t>(KEYBOARD_MOUSE.report[i].size);
    CHECK(host.control_read({0x81, 6, 0, 0x22, i, 0, size, 0})->size() == size);
  }
  CHECK(host.in(1).pid == PID_NAK);
  // All-ones data gives the most bit stuffing.
  queue(host, 0, Bytes(8, 0xFF));
  CHECK(host.in(1).payload == Bytes(8, 0xFF));
  CHECK(host.earliest_reply >= 2);
  CHECK(host.latest_reply <= 6.5);
}

void test_timing_sweep() {
  for (const uint32_t read_cost : {8U, 20U, 35U}) {
    for (const double drift : {0.985, 1.0, 1.015}) {
      for (const double jitter : {0.0, 12.0}) {
        test_enumeration_at({read_cost, DEVICE_BIT * drift, jitter});
      }
    }
  }
  test_enumeration_at({20, DEVICE_BIT, 5, 0xFFFFF000U});
  for (const uint32_t read_cost : {8U, 16U, 24U}) {
    for (const double drift : {0.985, 1.0, 1.015}) {
      for (const double jitter : {0.0, 8.0})
        test_enumeration_at({read_cost, ESP8266_BIT * drift, jitter}, ESP8266_BIT);
    }
  }
}

// Regressions from the first test on a real computer: both lines are low for up to 300 ns at each
// change, which was taken for the end of the packet, and handling a bit takes time of its own, which
// made the receiver lose bits.
void test_slow_edges_and_slow_code() {
  for (const double crossing : {6.0, 30.0, 45.0}) {
    for (const uint32_t bit_cost : {30U, 60U, 90U}) {
      if (crossing > 40 && bit_cost > 60)
        continue;  // more than half a bit of delay: beyond what the receiver promises
      for (const double drift : {0.985, 1.0, 1.015})
        test_enumeration_at({16, DEVICE_BIT * drift, 8, 0, 0, crossing, bit_cost});
    }
  }
  // The ESP8266 has two thirds of the cycles.
  for (const double crossing : {6.0, 30.0}) {
    for (const uint32_t bit_cost : {20U, 30U})
      test_enumeration_at({12, ESP8266_BIT, 5, 0, 0, crossing, bit_cost}, ESP8266_BIT);
  }
}

// How many of 20000 polls go wrong. Regression: on a real computer 1 in 1000 did, because an edge that
// was seen late hid the 1 before it, and Windows then reset the device a few times per minute.
uint32_t lost_polls(const Timing &timing) {
  Host host({20, DEVICE_BIT, 5});
  host.enumerate();
  host.change_timing(timing);
  uint32_t lost = 0;
  for (int i = 0; i < 20000; i++)
    lost += host.in(1).pid != PID_NAK ? 1 : 0;
  return lost;
}

void test_no_poll_is_lost() {
  // Computers and hubs keep their clock within 0.25 %; the sweeps above cover more.
  for (const double drift : {0.995, 1.0, 1.005}) {
    // From about 70 (plus the delay, plus 32 for reading the pins) single polls begin to get lost.
    for (const uint32_t bit_cost : {40U, 50U, 60U}) {
      const uint32_t lost = lost_polls({30, DEVICE_BIT * drift, 5, 0, 0, 20, bit_cost, 30});
      std::printf("drift %.3f, %u to %u cycles per bit: %u of 20000 polls lost\n", drift, bit_cost, bit_cost + 30, lost);
      CHECK(lost == 0 || std::getenv("SOFT_USB_REPORT_ONLY") != nullptr);
    }
  }
}

void test_unreadable_packet_counts_once() {
  Host host({20, DEVICE_BIT, 5});
  host.enumerate();
  const uint32_t errors = host.shared.errors;
  Bytes too_long = Host::data(PID_DATA0, Bytes(20, 0x55));
  CHECK(host.exchange({too_long}).pid == 0);
  CHECK(host.shared.errors == errors + 1);
  CHECK(host.in(1).pid == PID_NAK);
}

void test_slow_reply_keeps_its_shape() {
  // The host would accept an answer until 7.5 bit times; the decoder checks the length of every bit.
  Host host({16, ESP8266_BIT, 5, 0, 350}, KEYBOARD_MOUSE, ESP8266_BIT);
  host.enumerate();
  CHECK(host.earliest_reply > 3);
  CHECK(host.latest_reply < 7.5);
}

void test_silent_host_does_not_block_an_interrupt() {
  HostOf<true> host({16, ESP8266_BIT, 5}, KEYBOARD_MOUSE, ESP8266_BIT);
  host.enumerate();
  host.power_off();
  CHECK(!host.shared.configured);
}

void test_shared_interface() {
  Host host({20, DEVICE_BIT, 5}, EVERYTHING);
  host.enumerate();
  // Gamepad report with its id in front: the longest that low speed carries.
  const Bytes pad{3, 128, 128, 128, 128, 0x18, 0, 0};
  queue(host, 1, pad);
  CHECK(host.in(2).payload == pad);
  // The boot protocol means nothing to an interface that does not offer it.
  CHECK(host.control_write({0x21, 0x0B, 0, 0, 1, 0, 0, 0}));
  queue(host, 1, {4, 1, 5, 0xFB, 1});
  CHECK((host.in(2).payload == Bytes{4, 1, 5, 0xFB, 1}));
  CHECK((*host.control_read({0xA1, 1, 3, 1, 1, 0, 8, 0}))[0] == 3);
}

void test_single_interface() {
  Host host({20, DEVICE_BIT, 5}, KEYBOARD_ONLY);
  host.enumerate();
  CHECK(host.in(1).pid == PID_NAK);
  CHECK(host.in(2).pid == 0);
  CHECK(host.control_read({0x81, 6, 0, 0x22, 1, 0, 9, 0}) == nullptr);
}

void test_reset_nobody_saw() {
  HostOf<true> host({16, ESP8266_BIT, 5}, KEYBOARD_MOUSE, ESP8266_BIT);
  host.enumerate();
  // Another device is set up on the same hub while we are polled: not for us.
  CHECK(host.in(1).pid == PID_NAK);
  CHECK(host.exchange({Host::token(PID_SETUP, 0, 0), Host::data(PID_DATA0, {0x80, 6, 0, 1, 0, 0, 8, 0})}).pid == 0);
  CHECK(host.shared.configured);
  host.unwatched_reset();
  CHECK(host.control_read({0x80, 6, 0, 1, 0, 0, 18, 0})->size() == 18);
  CHECK(!host.shared.configured);
}

void test_strings_and_unknown_requests() {
  Host host({20, DEVICE_BIT, 5});
  host.enumerate();
  const auto product = host.control_read({0x80, 6, 2, 3, 9, 4, 255, 0});
  CHECK(product->size() == 20 && (*product)[0] == 20);
  // The manufacturer string is a multiple of 8 bytes, so a zero-length packet has to end it.
  CHECK(host.control_read({0x80, 6, 1, 3, 9, 4, 255, 0})->size() == 16);
  CHECK(host.control_read({0x80, 6, 0, 6, 0, 0, 10, 0}) == nullptr);  // no device qualifier at low speed
  CHECK(host.control_read({0x80, 6, 0, 1, 0, 0, 18, 0})->size() == 18);  // a stall ends with the next setup
}

void test_reports_and_toggles() {
  Host host({20, DEVICE_BIT, 5});
  host.enumerate();
  const Bytes press{2, 0, 4, 0, 0, 0, 0, 0};
  queue(host, 0, press);
  const Reply lost = host.in(1, false);
  CHECK(lost.pid == PID_DATA0 && lost.payload == press);
  CHECK(host.shared.reports[0].full);  // without an ACK the report is sent again, unchanged
  const Reply again = host.in(1);
  CHECK(again.pid == PID_DATA0 && again.payload == press);
  CHECK(!host.shared.reports[0].full);
  queue(host, 0, Bytes(8, 0));
  CHECK(host.in(1).pid == PID_DATA1);
  CHECK(host.in(1).pid == PID_NAK);

  queue(host, 1, {1, 5, 0xFB, 1});
  CHECK((host.in(2).payload == Bytes{1, 5, 0xFB, 1}));
  CHECK(host.control_write({0x21, 0x0B, 0, 0, 1, 0, 0, 0}));  // mouse to boot protocol
  queue(host, 1, {1, 5, 0xFB, 1});
  CHECK((host.in(2).payload == Bytes{1, 5, 0xFB}));
}

void test_leds_idle_and_halt() {
  Host host({20, DEVICE_BIT, 5});
  host.enumerate();
  CHECK(host.control_write({0x21, 0x0A, 0, 0, 0, 0, 0, 0}));
  CHECK(host.control_write({0x21, 0x09, 0, 2, 0, 0, 1, 0}, {0x02}));
  CHECK(host.shared.leds == 2);
  CHECK(host.control_write({0x02, 3, 0, 0, 0x81, 0, 0, 0}));
  CHECK(host.in(1).pid == PID_STALL);
  CHECK((*host.control_read({0x82, 0, 0, 0, 0x81, 0, 2, 0}))[0] == 1);
  CHECK(host.control_write({0x02, 1, 0, 0, 0x81, 0, 0, 0}));
  CHECK(host.in(1).pid == PID_NAK);
}

void test_ignores_what_is_not_for_it() {
  Host host({20, DEVICE_BIT, 5});
  host.enumerate();
  CHECK(host.exchange({Host::token(PID_IN, 41, 1)}).pid == 0);
  Bytes bad_token = Host::token(PID_IN, 42, 1);
  bad_token[2] ^= 0x80;
  const uint32_t errors = host.shared.errors;
  CHECK(host.exchange({bad_token}).pid == 0);
  CHECK(host.shared.errors == errors + 1);
  Bytes bad_data = Host::data(PID_DATA0, {0x80, 6, 0, 1, 0, 0, 18, 0});
  bad_data[3] ^= 1;
  CHECK(host.exchange({Host::token(PID_SETUP, 42, 0), bad_data}).pid == 0);
  // An ACK another device earned must not complete our report.
  queue(host, 0, Bytes(8, 0));
  CHECK(host.in(1, false).pid == PID_DATA0);
  CHECK(host.exchange({Host::token(PID_IN, 41, 1), {PID_ACK}}).pid == 0);
  CHECK(host.shared.reports[0].full);
}

void test_keep_alive_and_reset() {
  Host host({20, DEVICE_BIT, 5});
  host.enumerate();
  for (int i = 0; i < 5; i++)
    host.se0(2);
  CHECK(host.shared.configured);
  CHECK(host.in(1).pid == PID_NAK);
  queue(host, 0, Bytes(8, 0));
  host.bus_reset();
  CHECK(!host.shared.configured);
  CHECK(!host.shared.reports[0].full);  // old key strokes must not reach the next boot stage
  host.enumerate();
}

void test_address_without_readable_ack() {
  Host host({20, DEVICE_BIT, 5});
  host.bus_reset();
  CHECK(host.setup({0x00, 5, 42, 0, 0, 0, 0, 0}).pid == PID_ACK);
  CHECK(host.in(0, false).pid == PID_DATA1);
  host.address = 42;
  CHECK(host.control_read({0x80, 6, 0, 1, 0, 0, 18, 0})->size() == 18);
}

void test_flush() {
  Host host({20, DEVICE_BIT, 5});
  host.enumerate();
  queue(host, 0, Bytes(8, 1));
  host.shared.flush = true;
  host.idle(40);
  CHECK(!host.shared.flush);
  CHECK(host.in(1).pid == PID_NAK);
}

void test_recovers_from_noise() {
  std::mt19937 random{7};
  Host host({20, DEVICE_BIT, 5});
  for (int i = 0; i < 300; i++)
    host.noise(random);
  host.enumerate();
}

}  // namespace

int main() {
  test_timing_sweep();
  test_strings_and_unknown_requests();
  test_slow_edges_and_slow_code();
  test_no_poll_is_lost();
  test_unreadable_packet_counts_once();
  test_slow_reply_keeps_its_shape();
  test_silent_host_does_not_block_an_interrupt();
  test_shared_interface();
  test_single_interface();
  test_reset_nobody_saw();
  test_reports_and_toggles();
  test_leds_idle_and_halt();
  test_ignores_what_is_not_for_it();
  test_keep_alive_and_reset();
  test_address_without_readable_ack();
  test_flush();
  test_recovers_from_noise();
  std::puts("soft_usb_engine: all tests passed");
}
