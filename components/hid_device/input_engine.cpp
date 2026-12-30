#include "input_engine.h"

#include <algorithm>
#include <iterator>

namespace esphome::hid_device {
namespace {

struct Name {
  std::string_view name;
  uint16_t value;
};

template<size_t N> std::optional<uint16_t> find(const Name (&table)[N], std::string_view name) {
  for (const auto &entry : table) {
    if (entry.name == name)
      return entry.value;
  }
  return std::nullopt;
}

uint16_t word(const uint8_t *data) { return static_cast<uint16_t>(data[0] | (data[1] << 8)); }

void put_word(uint8_t *out, uint16_t value) {
  out[0] = static_cast<uint8_t>(value);
  out[1] = static_cast<uint8_t>(value >> 8);
}

#ifdef USE_HID_DEVICE_GAMEPAD
int16_t axis(const PadState &state, PadAxis axis) { return state.axes[static_cast<size_t>(axis)]; }

// -32767..32767 to 1..255 with 128 in the middle.
uint8_t stick8(int16_t value) { return static_cast<uint8_t>(128 + value * 127 / 32767); }

// 0..32767 to 0..`max`.
uint16_t trigger(int16_t value, int max) { return static_cast<uint16_t>(value * max / 32767); }

// 0 = up, clockwise to 7 = up-left; 8 = centred. Opposite directions cancel each other.
uint8_t hat(uint16_t buttons) {
  const int x = ((buttons & PAD_RIGHT) != 0 ? 1 : 0) - ((buttons & PAD_LEFT) != 0 ? 1 : 0);
  const int y = ((buttons & PAD_DOWN) != 0 ? 1 : 0) - ((buttons & PAD_UP) != 0 ? 1 : 0);
  if (y < 0)
    return x == 0 ? 0 : x > 0 ? 1 : 7;
  if (y > 0)
    return x == 0 ? 4 : x > 0 ? 3 : 5;
  return x == 0 ? 8 : x > 0 ? 2 : 6;
}

struct ButtonBit {
  uint16_t button;
  uint16_t bit;
};

template<size_t N> uint16_t map_buttons(uint16_t buttons, const ButtonBit (&table)[N]) {
  uint16_t result = 0;
  for (const auto &entry : table) {
    if ((buttons & entry.button) != 0)
      result = static_cast<uint16_t>(result | entry.bit);
  }
  return result;
}

#if defined(USE_HID_DEVICE_PAD_GENERIC) || defined(USE_HID_DEVICE_PAD_DS4)
// Button order of DirectInput and PlayStation pads: X, A, B, Y (square, cross, circle, triangle), LB,
// RB, LT, RT, back, start, left stick, right stick, guide.
uint16_t classic_buttons(const PadState &state) {
  static constexpr ButtonBit BUTTONS[] = {
      {PAD_X, 1U << 0},  {PAD_A, 1U << 1},    {PAD_B, 1U << 2},     {PAD_Y, 1U << 3},
      {PAD_LB, 1U << 4}, {PAD_RB, 1U << 5},   {PAD_BACK, 1U << 8},  {PAD_START, 1U << 9},
      {PAD_LS, 1U << 10}, {PAD_RS, 1U << 11}, {PAD_GUIDE, 1U << 12},
  };
  uint16_t result = map_buttons(state.buttons, BUTTONS);
  if (axis(state, PadAxis::LEFT_TRIGGER) > 0)
    result |= 1U << 6;
  if (axis(state, PadAxis::RIGHT_TRIGGER) > 0)
    result |= 1U << 7;
  return result;
}

void put_sticks8(const PadState &state, uint8_t *out) {
  for (size_t i = 0; i < 4; i++)
    out[i] = stick8(state.axes[i]);
}
#endif

#ifdef USE_HID_DEVICE_PAD_GENERIC
uint8_t format_generic(const PadState &state, uint8_t *out) {
  put_sticks8(state, out);
  const uint32_t bits = hat(state.buttons) | (static_cast<uint32_t>(classic_buttons(state)) << 4);
  put_word(out + 4, static_cast<uint16_t>(bits));
  out[6] = static_cast<uint8_t>(bits >> 16);
  return 7;
}
#endif

#ifdef USE_HID_DEVICE_PAD_XINPUT
uint8_t format_xinput(const PadState &state, uint8_t *out) {
  static constexpr ButtonBit BUTTONS[] = {
      {PAD_UP, 0x0001},   {PAD_DOWN, 0x0002}, {PAD_LEFT, 0x0004}, {PAD_RIGHT, 0x0008}, {PAD_START, 0x0010},
      {PAD_BACK, 0x0020}, {PAD_LS, 0x0040},   {PAD_RS, 0x0080},   {PAD_LB, 0x0100},    {PAD_RB, 0x0200},
      {PAD_GUIDE, 0x0400}, {PAD_A, 0x1000},   {PAD_B, 0x2000},    {PAD_X, 0x4000},     {PAD_Y, 0x8000},
  };
  std::fill_n(out, 20, uint8_t{0});
  out[1] = 20;
  put_word(out + 2, map_buttons(state.buttons, BUTTONS));
  out[4] = static_cast<uint8_t>(trigger(axis(state, PadAxis::LEFT_TRIGGER), 255));
  out[5] = static_cast<uint8_t>(trigger(axis(state, PadAxis::RIGHT_TRIGGER), 255));
  for (size_t i = 0; i < 4; i++) {
    // XInput counts up as positive.
    const int value = i % 2 == 0 ? state.axes[i] : -state.axes[i];
    put_word(out + 6 + 2 * i, static_cast<uint16_t>(value));
  }
  return 20;
}
#endif

#ifdef USE_HID_DEVICE_PAD_XBOX_BLE
uint8_t format_xbox_ble(const PadState &state, uint8_t *out) {
  static constexpr ButtonBit BUTTONS[] = {
      {PAD_A, 0x0001},    {PAD_B, 0x0002},     {PAD_X, 0x0008},     {PAD_Y, 0x0010},  {PAD_LB, 0x0040},
      {PAD_RB, 0x0080},   {PAD_BACK, 0x0400},  {PAD_START, 0x0800}, {PAD_GUIDE, 0x1000}, {PAD_LS, 0x2000},
      {PAD_RS, 0x4000},
  };
  for (size_t i = 0; i < 4; i++)
    put_word(out + 2 * i, static_cast<uint16_t>(32768 + state.axes[i]));
  put_word(out + 8, trigger(axis(state, PadAxis::LEFT_TRIGGER), 1023));
  put_word(out + 10, trigger(axis(state, PadAxis::RIGHT_TRIGGER), 1023));
  const uint8_t direction = hat(state.buttons);
  out[12] = direction == 8 ? 0 : static_cast<uint8_t>(direction + 1);
  put_word(out + 13, map_buttons(state.buttons, BUTTONS));
  out[15] = 0;  // share button
  return 16;
}
#endif

#ifdef USE_HID_DEVICE_PAD_DS4
uint8_t format_ds4(const PadState &state, uint8_t counter, uint8_t *out) {
  std::fill_n(out, 63, uint8_t{0});
  put_sticks8(state, out);
  const uint32_t bits = hat(state.buttons) | (static_cast<uint32_t>(classic_buttons(state)) << 4);
  put_word(out + 4, static_cast<uint16_t>(bits));
  out[6] = static_cast<uint8_t>((bits >> 16) | (static_cast<uint32_t>(counter) << 2));
  out[7] = static_cast<uint8_t>(trigger(axis(state, PadAxis::LEFT_TRIGGER), 255));
  out[8] = static_cast<uint8_t>(trigger(axis(state, PadAxis::RIGHT_TRIGGER), 255));
  put_word(out + 9, static_cast<uint16_t>(counter * 188));  // sensor clock, 5.33 us per step
  put_word(out + 20, 8192);                                  // lying flat: 1 g downwards
  out[29] = 0x1B;                                            // cable connected, battery full
  out[34] = 0x80;                                            // no finger on the touchpad
  out[38] = 0x80;
  return 63;
}
#endif
#endif  // USE_HID_DEVICE_GAMEPAD

}  // namespace

#ifdef USE_HID_DEVICE_GAMEPAD
std::optional<uint16_t> parse_pad_button(std::string_view name) {
  static constexpr Name NAMES[] = {
      {"a", PAD_A},         {"cross", PAD_A},   {"b", PAD_B},       {"circle", PAD_B},  {"x", PAD_X},
      {"square", PAD_X},    {"y", PAD_Y},       {"triangle", PAD_Y}, {"lb", PAD_LB},    {"l1", PAD_LB},
      {"rb", PAD_RB},       {"r1", PAD_RB},     {"back", PAD_BACK}, {"share", PAD_BACK}, {"start", PAD_START},
      {"options", PAD_START}, {"guide", PAD_GUIDE}, {"ps", PAD_GUIDE}, {"ls", PAD_LS},  {"l3", PAD_LS},
      {"rs", PAD_RS},       {"r3", PAD_RS},     {"up", PAD_UP},     {"down", PAD_DOWN}, {"left", PAD_LEFT},
      {"right", PAD_RIGHT},
  };
  return find(NAMES, name);
}

std::optional<PadAxis> parse_pad_axis(std::string_view name) {
  static constexpr Name NAMES[] = {
      {"left_x", 0}, {"left_y", 1}, {"right_x", 2}, {"right_y", 3}, {"left_trigger", 4}, {"right_trigger", 5},
  };
  const auto value = find(NAMES, name);
  return value ? std::optional(static_cast<PadAxis>(*value)) : std::nullopt;
}

uint8_t format_pad(const PadState &state, PadFormat format, [[maybe_unused]] uint8_t counter, uint8_t *out) {
  switch (format) {
#ifdef USE_HID_DEVICE_PAD_GENERIC
    case PadFormat::GENERIC:
      return format_generic(state, out);
#endif
#ifdef USE_HID_DEVICE_PAD_XINPUT
    case PadFormat::XINPUT:
      return format_xinput(state, out);
#endif
#ifdef USE_HID_DEVICE_PAD_XBOX_BLE
    case PadFormat::XBOX_BLE:
      return format_xbox_ble(state, out);
#endif
#ifdef USE_HID_DEVICE_PAD_DS4
    case PadFormat::DS4:
      return format_ds4(state, counter, out);
#endif
    default:
      return 0;
  }
}
#endif

#ifdef USE_HID_DEVICE_MEDIA
std::optional<uint16_t> parse_media_key(std::string_view name) {
  static constexpr Name NAMES[] = {
      {"play_pause", 0xCD},   {"play", 0xB0},      {"pause", 0xB1},      {"stop", 0xB7},
      {"next", 0xB5},         {"previous", 0xB6},  {"volume_up", 0xE9},  {"volume_down", 0xEA},
      {"mute", 0xE2},         {"brightness_up", 0x6F}, {"brightness_down", 0x70}, {"calculator", 0x192},
      {"browser_home", 0x223}, {"mail", 0x18A},    {"sleep", 0x32},      {"power", 0x30},
  };
  return find(NAMES, name);
}
#endif

#ifdef USE_HID_DEVICE_MOUSE
std::optional<uint8_t> parse_mouse_button(std::string_view name) {
  static constexpr Name NAMES[] = {
      {"", 1}, {"left", 1}, {"right", 2}, {"middle", 4}, {"back", 8}, {"forward", 16},
  };
  const auto value = find(NAMES, name);
  return value ? std::optional(static_cast<uint8_t>(*value)) : std::nullopt;
}
#endif

void InputEngine::key_(uint8_t modifiers, uint8_t usage, bool down) {
  if (!down) {
    this->modifiers_ = static_cast<uint8_t>(this->modifiers_ & ~modifiers);
    if (usage != 0)
      std::replace(std::begin(this->keys_), std::end(this->keys_), usage, uint8_t{0});
    return;
  }
  this->modifiers_ |= modifiers;
  if (usage == 0 || std::find(std::begin(this->keys_), std::end(this->keys_), usage) != std::end(this->keys_))
    return;
  auto *free = std::find(std::begin(this->keys_), std::end(this->keys_), uint8_t{0});
  if (free != std::end(this->keys_))
    *free = usage;
}

void InputEngine::apply_(const Command &command, bool down) {
  const uint8_t *data = command.data;
  const uint16_t value = word(data);
  switch (command.op) {
    case Op::KEY_TAP:
    case Op::KEY_DOWN:
    case Op::KEY_UP:
      this->key_(data[0], data[1], down);
      break;
    case Op::MOUSE_MOVE:
      for (size_t i = 0; i < 3; i++)
        this->mouse_delta_[i] = static_cast<int8_t>(data[i]);
      break;
    case Op::MOUSE_TAP:
    case Op::MOUSE_DOWN:
    case Op::MOUSE_UP:
      this->mouse_buttons_ =
          static_cast<uint8_t>(down ? this->mouse_buttons_ | data[0] : this->mouse_buttons_ & ~data[0]);
      break;
    case Op::MEDIA_TAP:
      this->media_ = down ? value : uint16_t{0};
      break;
    case Op::PAD_TAP:
    case Op::PAD_DOWN:
    case Op::PAD_UP:
      this->pad_.buttons = static_cast<uint16_t>(down ? this->pad_.buttons | value : this->pad_.buttons & ~value);
      break;
    case Op::PAD_AXIS:
      this->pad_.axes[data[0]] = static_cast<int16_t>(word(data + 1));
      break;
  }
}

namespace {
bool is_tap(Op op) {
  return op == Op::KEY_TAP || op == Op::MOUSE_TAP || op == Op::MEDIA_TAP || op == Op::PAD_TAP;
}

Function function_of(Op op) {
  if (op <= Op::KEY_UP)
    return Function::KEYBOARD;
  if (op <= Op::MOUSE_UP)
    return Function::MOUSE;
  return op == Op::MEDIA_TAP ? Function::MEDIA : Function::GAMEPAD;
}
}  // namespace

Report InputEngine::next() {
  const Command command = this->queue_.front();
  const bool up = this->release_next_ || command.op == Op::KEY_UP || command.op == Op::MOUSE_UP ||
                  command.op == Op::PAD_UP;
  this->apply_(command, !up);
  if (is_tap(command.op) && !this->release_next_) {
    this->release_next_ = true;
  } else {
    this->release_next_ = false;
    this->queue_.pop_front();
  }
  return this->current(function_of(command.op));
}

Report InputEngine::current(Function function) {
  Report report;
  report.function = function;
  switch (function) {
    case Function::KEYBOARD:
      report.size = 8;
      report.data[0] = this->modifiers_;
      std::copy(std::begin(this->keys_), std::end(this->keys_), report.data + 2);
      break;
    case Function::MOUSE:
      report.size = 4;
      report.data[0] = this->mouse_buttons_;
      for (size_t i = 0; i < 3; i++) {
        report.data[1 + i] = static_cast<uint8_t>(this->mouse_delta_[i]);
        this->mouse_delta_[i] = 0;  // a movement is reported once
      }
      break;
    case Function::MEDIA:
      report.size = 2;
      put_word(report.data, this->media_);
      break;
    case Function::GAMEPAD:
#ifdef USE_HID_DEVICE_GAMEPAD
      report.size = format_pad(this->pad_, this->pad_format_, this->pad_counter_++, report.data);
#endif
      break;
  }
  return report;
}

Function InputEngine::next_function() const { return function_of(this->queue_.front().op); }

void InputEngine::reset(Function function) {
  if (!this->queue_.empty() && this->next_function() == function)
    this->release_next_ = false;
  std::erase_if(this->queue_, [function](const Command &command) { return function_of(command.op) == function; });
  this->clear_(function);
}

void InputEngine::reset() {
  this->queue_.clear();
  this->release_next_ = false;
  for (const auto function : {Function::KEYBOARD, Function::MOUSE, Function::MEDIA, Function::GAMEPAD})
    this->clear_(function);
}

void InputEngine::clear_(Function function) {
  switch (function) {
    case Function::KEYBOARD:
      this->modifiers_ = 0;
      std::fill(std::begin(this->keys_), std::end(this->keys_), uint8_t{0});
      break;
    case Function::MOUSE:
      this->mouse_buttons_ = 0;
      std::fill(std::begin(this->mouse_delta_), std::end(this->mouse_delta_), int8_t{0});
      break;
    case Function::MEDIA:
      this->media_ = 0;
      break;
    case Function::GAMEPAD:
      this->pad_ = {};
      break;
  }
}

bool InputEngine::active() const {
  const auto pressed = [](auto value) { return value != 0; };
  return !this->queue_.empty() || this->modifiers_ != 0 || this->mouse_buttons_ != 0 || this->media_ != 0 ||
         this->pad_.buttons != 0 || std::any_of(std::begin(this->keys_), std::end(this->keys_), pressed) ||
         std::any_of(std::begin(this->pad_.axes), std::end(this->pad_.axes), pressed);
}

}  // namespace esphome::hid_device
