#pragma once
// What is pressed, what is still to be sent, and how it looks on the wire. No ESP or ESPHome
// dependencies, so the tests run it on a PC. Only the selected functions are compiled in.

#if __has_include("esphome/core/defines.h")
#include "esphome/core/defines.h"  // the selected functions; the tests set them on the command line
#endif

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string_view>

#include "keymap.h"

namespace esphome::hid_device {

enum class Function : uint8_t { KEYBOARD, MOUSE, MEDIA, GAMEPAD };

enum class PadFormat : uint8_t {
  GENERIC,   // 7 bytes, fits software USB together with a report id
  XINPUT,    // 20 bytes, wired Xbox 360 controller
  XBOX_BLE,  // 16 bytes, Xbox Series X controller over Bluetooth
  DS4,       // 63 bytes, DualShock 4 over USB
};

enum class Op : uint8_t {
  KEY_TAP,  // modifiers, usage
  KEY_DOWN,
  KEY_UP,
  MOUSE_MOVE,  // x, y, wheel
  MOUSE_TAP,   // button mask
  MOUSE_DOWN,
  MOUSE_UP,
  MEDIA_TAP,  // usage, little-endian
  PAD_TAP,    // button mask, little-endian
  PAD_DOWN,
  PAD_UP,
  PAD_AXIS,  // PadAxis, value, little-endian
};

struct Command {
  Op op;
  uint8_t data[3];
};
static_assert(sizeof(Command) == 4);

// Right Ctrl held, Scroll Lock twice: a Windows with CrashOnCtrlScroll=1 stops with a blue screen and
// saves a memory dump. Right Ctrl has no key name, so no action or text field sends this by accident.
inline constexpr Command CRASH_WINDOWS[] = {
    {Op::KEY_DOWN, {MOD_RIGHT_CTRL, 0}},
    {Op::KEY_TAP, {0, 0x47}},
    {Op::KEY_TAP, {0, 0x47}},
    {Op::KEY_UP, {MOD_RIGHT_CTRL, 0}},
};

// Bits of PadState::buttons.
enum PadButton : uint16_t {
  PAD_A = 1U << 0,
  PAD_B = 1U << 1,
  PAD_X = 1U << 2,
  PAD_Y = 1U << 3,
  PAD_LB = 1U << 4,
  PAD_RB = 1U << 5,
  PAD_BACK = 1U << 6,
  PAD_START = 1U << 7,
  PAD_GUIDE = 1U << 8,
  PAD_LS = 1U << 9,
  PAD_RS = 1U << 10,
  PAD_UP = 1U << 11,
  PAD_DOWN = 1U << 12,
  PAD_LEFT = 1U << 13,
  PAD_RIGHT = 1U << 14,
};

enum class PadAxis : uint8_t { LEFT_X, LEFT_Y, RIGHT_X, RIGHT_Y, LEFT_TRIGGER, RIGHT_TRIGGER, COUNT };

struct PadState {
  uint16_t buttons{0};
  // Sticks -32767..32767, right and down positive; triggers 0..32767.
  int16_t axes[static_cast<size_t>(PadAxis::COUNT)]{};
};

struct Report {
  Function function{};
  uint8_t size{0};
#ifdef USE_HID_DEVICE_PAD_DS4
  uint8_t data[63]{};
#else
  uint8_t data[20]{};
#endif
};

std::optional<uint16_t> parse_pad_button(std::string_view name);
std::optional<PadAxis> parse_pad_axis(std::string_view name);
std::optional<uint16_t> parse_media_key(std::string_view name);
std::optional<uint8_t> parse_mouse_button(std::string_view name);

// Writes the gamepad report and returns its size.
uint8_t format_pad(const PadState &state, PadFormat format, uint8_t counter, uint8_t *out);

class InputEngine {
 public:
  void set_pad_format(PadFormat format) { this->pad_format_ = format; }

  bool has_room(size_t commands) const { return this->queue_.size() + commands <= MAX_COMMANDS; }
  void push(const Command &command) { this->queue_.push_back(command); }
  bool empty() const { return this->queue_.empty(); }
  size_t size() const { return this->queue_.size(); }

  Function next_function() const;

  // The next command moves the mouse, a stick or a trigger: no pause is needed after it.
  bool next_is_motion() const {
    return this->queue_.front().op == Op::MOUSE_MOVE || this->queue_.front().op == Op::PAD_AXIS;
  }

  // Applies the next step and returns the report that shows it. Only call when not empty.
  Report next();
  // The report for a function in its present state.
  Report current(Function function);

  // Forgets the queue and everything held.
  void reset();
  // The same for one function.
  void reset(Function function);
  // True while a key, button or axis is held or a command waits.
  bool active() const;

#ifdef USE_ESP8266
  static constexpr size_t MAX_COMMANDS = 512;
#else
  static constexpr size_t MAX_COMMANDS = 2048;
#endif

 protected:
  void apply_(const Command &command, bool down);
  void clear_(Function function);
  void key_(uint8_t modifiers, uint8_t usage, bool down);

  std::deque<Command> queue_;
  bool release_next_{false};  // the front command is a tap whose press went out
  uint8_t modifiers_{0};
  uint8_t keys_[6]{};
  uint8_t mouse_buttons_{0};
  int8_t mouse_delta_[3]{};
  uint16_t media_{0};
  PadState pad_;
  uint8_t pad_counter_{0};
  PadFormat pad_format_{PadFormat::GENERIC};
};

}  // namespace esphome::hid_device
