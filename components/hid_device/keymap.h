#pragma once
// Text and key names to HID usages, for US and German layouts. The PC decides what a key means:
// firmware setup and GRUB normally use the US layout, the running system often the German one.

#if __has_include("esphome/core/defines.h")
#include "esphome/core/defines.h"  // the selected functions; the tests set them on the command line
#endif

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace esphome::hid_device {

enum class Layout : uint8_t { US, DE };

struct KeyStroke {
  uint8_t modifiers;
  uint8_t usage;
  bool operator==(const KeyStroke &other) const = default;
};

static constexpr uint8_t MOD_CTRL = 0x01;
static constexpr uint8_t MOD_SHIFT = 0x02;
static constexpr uint8_t MOD_ALT = 0x04;
static constexpr uint8_t MOD_GUI = 0x08;
static constexpr uint8_t MOD_ALTGR = 0x40;
static constexpr uint8_t MOD_RIGHT_CTRL = 0x10;  // without a name on purpose, see CRASH_WINDOWS

// Key strokes that produce `text`. Returns nothing if a character is not on the layout, so a password
// is never typed with a hole in it.
std::optional<std::vector<KeyStroke>> text_to_strokes(std::string_view text, Layout layout);

// Parses "f11", "ctrl+alt+delete" or "0x29" (raw usage). A modifier on its own is allowed.
std::optional<KeyStroke> parse_combo(std::string_view combo);

}  // namespace esphome::hid_device
