#include "../../components/hid_device/input_engine.h"

#include <initializer_list>
#include <vector>

#include "check.h"

using namespace esphome::hid_device;
using Bytes = std::vector<uint8_t>;

namespace {

Bytes bytes(const Report &report) { return {report.data, report.data + report.size}; }

Bytes pad(uint16_t buttons, std::initializer_list<int16_t> axes, PadFormat format) {
  PadState state;
  state.buttons = buttons;
  size_t i = 0;
  for (const int16_t value : axes)
    state.axes[i++] = value;
  uint8_t out[63];
  const uint8_t size = format_pad(state, format, 1, out);
  return {out, out + size};
}

void test_tap_keeps_held_keys() {
  InputEngine engine;
  CHECK(engine.empty() && !engine.active());
  engine.push({Op::KEY_DOWN, {MOD_SHIFT, 0}});
  engine.push({Op::KEY_TAP, {0, 0x04}});
  engine.push({Op::KEY_UP, {MOD_SHIFT, 0}});
  CHECK((bytes(engine.next()) == Bytes{2, 0, 0, 0, 0, 0, 0, 0}));
  CHECK((bytes(engine.next()) == Bytes{2, 0, 4, 0, 0, 0, 0, 0}));
  CHECK((bytes(engine.next()) == Bytes{2, 0, 0, 0, 0, 0, 0, 0}));
  CHECK(engine.active());
  CHECK((bytes(engine.next()) == Bytes(8, 0)));
  CHECK(engine.empty() && !engine.active());
}

void test_more_keys_than_slots() {
  InputEngine engine;
  for (uint8_t usage = 4; usage < 11; usage++)
    engine.push({Op::KEY_DOWN, {0, usage}});
  Report last;
  while (!engine.empty())
    last = engine.next();
  CHECK((bytes(last) == Bytes{0, 0, 4, 5, 6, 7, 8, 9}));
  engine.reset();
  CHECK(!engine.active());
  CHECK((bytes(engine.current(Function::KEYBOARD)) == Bytes(8, 0)));
}

void test_crash_windows() {
  InputEngine engine;
  for (const auto &command : CRASH_WINDOWS)
    engine.push(command);
  const Bytes held{0x10, 0, 0, 0, 0, 0, 0, 0};
  const Bytes pressed{0x10, 0, 0x47, 0, 0, 0, 0, 0};
  for (const Bytes &expected : {held, pressed, held, pressed, held, Bytes(8, 0)})
    CHECK(bytes(engine.next()) == expected);
  CHECK(engine.empty() && !engine.active());
}

void test_mouse() {
  InputEngine engine;
  engine.push({Op::MOUSE_DOWN, {1}});
  engine.push({Op::MOUSE_MOVE, {5, 0xFB, 1}});
  engine.push({Op::MOUSE_UP, {1}});
  CHECK(!engine.next_is_motion());
  CHECK((bytes(engine.next()) == Bytes{1, 0, 0, 0}));
  CHECK(engine.next_is_motion());
  CHECK((bytes(engine.next()) == Bytes{1, 5, 0xFB, 1}));  // dragging
  CHECK((bytes(engine.current(Function::MOUSE)) == Bytes{1, 0, 0, 0}));  // moved only once
  CHECK((bytes(engine.next()) == Bytes{0, 0, 0, 0}));
}

void test_media_and_reset_during_tap() {
  InputEngine engine;
  engine.push({Op::MEDIA_TAP, {0xCD, 0}});
  CHECK((bytes(engine.next()) == Bytes{0xCD, 0}));
  CHECK(!engine.empty() && engine.active());
  engine.reset();
  engine.push({Op::MEDIA_TAP, {0x92, 1}});
  CHECK((bytes(engine.next()) == Bytes{0x92, 1}));
  CHECK((bytes(engine.next()) == Bytes{0, 0}));
  CHECK(engine.empty());
}

void test_reset_of_one_function() {
  InputEngine engine;
  engine.push({Op::MOUSE_TAP, {1}});
  engine.push({Op::KEY_TAP, {0, 4}});
  engine.push({Op::MOUSE_TAP, {2}});
  engine.next();
  engine.reset(Function::MOUSE);
  CHECK(engine.size() == 1 && engine.next_function() == Function::KEYBOARD);
  CHECK((bytes(engine.next()) == Bytes{0, 0, 4, 0, 0, 0, 0, 0}));
  CHECK((bytes(engine.next()) == Bytes(8, 0)));
  CHECK(engine.empty() && !engine.active());
}

void test_pad_neutral() {
  CHECK((pad(0, {}, PadFormat::GENERIC) == Bytes{128, 128, 128, 128, 0x08, 0, 0}));
  const Bytes xinput = pad(0, {}, PadFormat::XINPUT);
  CHECK(xinput.size() == 20 && xinput[0] == 0 && xinput[1] == 20 && xinput[2] == 0 && xinput[6] == 0);
  CHECK((pad(0, {}, PadFormat::XBOX_BLE) == Bytes{0, 128, 0, 128, 0, 128, 0, 128, 0, 0, 0, 0, 0, 0, 0, 0}));
  const Bytes ds4 = pad(0, {}, PadFormat::DS4);
  CHECK(ds4.size() == 63 && ds4[0] == 128 && ds4[4] == 0x08 && ds4[5] == 0 && ds4[6] == 1U << 2);
}

void test_pad_extremes() {
  const std::initializer_list<int16_t> axes{-32767, 32767, 32767, -32767, 32767, 0};
  const uint16_t buttons = PAD_A | PAD_UP | PAD_RIGHT | PAD_GUIDE;
  // Hat 1 = up-right, button 2 = A, button 7 = left trigger, button 13 = guide.
  CHECK((pad(buttons, axes, PadFormat::GENERIC) == Bytes{1, 255, 255, 1, 0x21, 0x04, 0x01}));
  // XInput counts up as positive.
  CHECK((pad(buttons, axes, PadFormat::XINPUT) ==
         Bytes{0, 20, 0x09, 0x14, 255, 0, 0x01, 0x80, 0x01, 0x80, 0xFF, 0x7F, 0xFF, 0x7F, 0, 0, 0, 0, 0, 0}));
  CHECK((pad(buttons, axes, PadFormat::XBOX_BLE) ==
         Bytes{0x01, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0, 0xFF, 0x03, 0, 0, 2, 0x01, 0x10, 0}));
  const Bytes ds4 = pad(buttons, axes, PadFormat::DS4);
  CHECK(ds4[0] == 1 && ds4[1] == 255 && ds4[4] == 0x21 && ds4[5] == 0x04 && ds4[6] == 0x05 && ds4[7] == 255);
  // Opposite directions cancel each other.
  CHECK(pad(PAD_LEFT | PAD_RIGHT, {}, PadFormat::GENERIC)[4] == 0x08);
}

void test_pad_axis_command() {
  InputEngine engine;
  engine.push({Op::PAD_AXIS, {static_cast<uint8_t>(PadAxis::LEFT_X), 0xFF, 0x7F}});
  CHECK(engine.next_is_motion());
  CHECK(bytes(engine.next())[0] == 255);
  CHECK(engine.active());  // a stick held to one side counts as held
}

void test_names() {
  CHECK(parse_pad_button("cross") == PAD_A && parse_pad_button("a") == PAD_A && !parse_pad_button("z"));
  CHECK(parse_pad_axis("right_trigger") == PadAxis::RIGHT_TRIGGER && !parse_pad_axis(""));
  CHECK(parse_media_key("play_pause") == 0xCD && !parse_media_key("bogus"));
  CHECK(parse_mouse_button("") == 1 && parse_mouse_button("forward") == 16 && !parse_mouse_button("x"));
}

}  // namespace

int main() {
  test_tap_keeps_held_keys();
  test_more_keys_than_slots();
  test_crash_windows();
  test_mouse();
  test_media_and_reset_during_tap();
  test_reset_of_one_function();
  test_pad_neutral();
  test_pad_extremes();
  test_pad_axis_command();
  test_names();
  std::puts("input_engine: all tests passed");
}
