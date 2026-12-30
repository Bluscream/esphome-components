#include "keymap.h"

#ifdef USE_HID_DEVICE_KEYBOARD

#include <charconv>

namespace esphome::hid_device {
namespace {

struct Symbol {
  char32_t character;
  KeyStroke stroke;
  bool dead{false};  // needs a following space to appear
};

struct NamedKey {
  std::string_view name;
  uint8_t usage;
};

constexpr uint8_t SPACE = 0x2C;
constexpr uint8_t SHIFT = MOD_SHIFT;
constexpr uint8_t ALTGR = MOD_ALTGR;

constexpr Symbol COMMON[] = {
    {U'\n', {0, 0x28}}, {U'\t', {0, 0x2B}}, {U' ', {0, SPACE}}, {U'!', {SHIFT, 0x1E}},
    {U'$', {SHIFT, 0x21}}, {U'%', {SHIFT, 0x22}}, {U',', {0, 0x36}}, {U'.', {0, 0x37}},
};

constexpr Symbol US[] = {
    {U'@', {SHIFT, 0x1F}}, {U'#', {SHIFT, 0x20}}, {U'^', {SHIFT, 0x23}}, {U'&', {SHIFT, 0x24}},
    {U'*', {SHIFT, 0x25}}, {U'(', {SHIFT, 0x26}}, {U')', {SHIFT, 0x27}}, {U'-', {0, 0x2D}},
    {U'_', {SHIFT, 0x2D}}, {U'=', {0, 0x2E}},     {U'+', {SHIFT, 0x2E}}, {U'[', {0, 0x2F}},
    {U'{', {SHIFT, 0x2F}}, {U']', {0, 0x30}},     {U'}', {SHIFT, 0x30}}, {U'\\', {0, 0x31}},
    {U'|', {SHIFT, 0x31}}, {U';', {0, 0x33}},     {U':', {SHIFT, 0x33}}, {U'\'', {0, 0x34}},
    {U'"', {SHIFT, 0x34}}, {U'`', {0, 0x35}},     {U'~', {SHIFT, 0x35}}, {U'<', {SHIFT, 0x36}},
    {U'>', {SHIFT, 0x37}}, {U'/', {0, 0x38}},     {U'?', {SHIFT, 0x38}},
};

constexpr Symbol DE[] = {
    {U'"', {SHIFT, 0x1F}},  {U'§', {SHIFT, 0x20}}, {U'&', {SHIFT, 0x23}},      {U'/', {SHIFT, 0x24}},
    {U'(', {SHIFT, 0x25}},  {U')', {SHIFT, 0x26}}, {U'=', {SHIFT, 0x27}},      {U'{', {ALTGR, 0x24}},
    {U'[', {ALTGR, 0x25}},  {U']', {ALTGR, 0x26}}, {U'}', {ALTGR, 0x27}},      {U'ß', {0, 0x2D}},
    {U'?', {SHIFT, 0x2D}},  {U'\\', {ALTGR, 0x2D}}, {U'´', {0, 0x2E}, true},   {U'`', {SHIFT, 0x2E}, true},
    {U'@', {ALTGR, 0x14}},  {U'€', {ALTGR, 0x08}}, {U'ü', {0, 0x2F}},          {U'Ü', {SHIFT, 0x2F}},
    {U'+', {0, 0x30}},      {U'*', {SHIFT, 0x30}}, {U'~', {ALTGR, 0x30}},      {U'#', {0, 0x32}},
    {U'\'', {SHIFT, 0x32}}, {U'ö', {0, 0x33}},     {U'Ö', {SHIFT, 0x33}},      {U'ä', {0, 0x34}},
    {U'Ä', {SHIFT, 0x34}},  {U'^', {0, 0x35}, true}, {U'°', {SHIFT, 0x35}},    {U'<', {0, 0x64}},
    {U'>', {SHIFT, 0x64}},  {U'|', {ALTGR, 0x64}}, {U';', {SHIFT, 0x36}},      {U':', {SHIFT, 0x37}},
    {U'-', {0, 0x38}},      {U'_', {SHIFT, 0x38}},
};

constexpr NamedKey MODIFIERS[] = {
    {"ctrl", MOD_CTRL}, {"control", MOD_CTRL}, {"shift", MOD_SHIFT}, {"alt", MOD_ALT},
    {"gui", MOD_GUI},   {"win", MOD_GUI},      {"super", MOD_GUI},   {"altgr", MOD_ALTGR},
};

constexpr NamedKey KEYS[] = {
    {"enter", 0x28},    {"return", 0x28}, {"esc", 0x29},         {"escape", 0x29},   {"backspace", 0x2A},
    {"tab", 0x2B},      {"space", 0x2C},  {"minus", 0x2D},       {"plus", 0x2E},     {"capslock", 0x39},
    {"print", 0x46},    {"sysrq", 0x46},  {"scrolllock", 0x47},  {"pause", 0x48},    {"insert", 0x49},
    {"ins", 0x49},      {"home", 0x4A},   {"pageup", 0x4B},      {"pgup", 0x4B},     {"delete", 0x4C},
    {"del", 0x4C},      {"end", 0x4D},    {"pagedown", 0x4E},    {"pgdn", 0x4E},     {"right", 0x4F},
    {"left", 0x50},     {"down", 0x51},   {"up", 0x52},          {"numlock", 0x53},  {"kp_divide", 0x54},
    {"kp_multiply", 0x55}, {"kp_minus", 0x56}, {"kp_plus", 0x57}, {"kp_enter", 0x58}, {"menu", 0x65},
};

template<size_t N> std::optional<Symbol> find_symbol(const Symbol (&table)[N], char32_t character) {
  for (const auto &symbol : table) {
    if (symbol.character == character)
      return symbol;
  }
  return std::nullopt;
}

template<size_t N> std::optional<uint8_t> find_named(const NamedKey (&table)[N], std::string_view name) {
  for (const auto &key : table) {
    if (key.name == name)
      return key.usage;
  }
  return std::nullopt;
}

std::optional<uint8_t> letter_or_digit(char32_t character) {
  if (character >= U'a' && character <= U'z')
    return static_cast<uint8_t>(0x04 + (character - U'a'));
  if (character >= U'1' && character <= U'9')
    return static_cast<uint8_t>(0x1E + (character - U'1'));
  if (character == U'0')
    return uint8_t{0x27};
  return std::nullopt;
}

std::optional<Symbol> find_character(char32_t character, Layout layout) {
  const bool upper = character >= U'A' && character <= U'Z';
  char32_t base = upper ? character + (U'a' - U'A') : character;
  if (layout == Layout::DE && (base == U'y' || base == U'z'))
    base = base == U'y' ? U'z' : U'y';
  if (const auto usage = letter_or_digit(base))
    return Symbol{character, {upper ? MOD_SHIFT : uint8_t{0}, *usage}};
  if (const auto symbol = find_symbol(COMMON, character))
    return symbol;
  return layout == Layout::DE ? find_symbol(DE, character) : find_symbol(US, character);
}

// Decodes one UTF-8 character and advances `position`; nothing on malformed input.
std::optional<char32_t> next_character(std::string_view text, size_t &position) {
  const auto lead = static_cast<uint8_t>(text[position++]);
  if (lead < 0x80)
    return lead;
  const size_t extra = (lead & 0xE0) == 0xC0 ? 1 : (lead & 0xF0) == 0xE0 ? 2 : (lead & 0xF8) == 0xF0 ? 3 : 0;
  if (extra == 0 || text.size() - position < extra)
    return std::nullopt;
  char32_t character = lead & (0x3FU >> extra);
  for (size_t i = 0; i < extra; i++) {
    const auto next = static_cast<uint8_t>(text[position++]);
    if ((next & 0xC0) != 0x80)
      return std::nullopt;
    character = (character << 6) | (next & 0x3FU);
  }
  return character;
}

std::optional<uint8_t> parse_number(std::string_view text, int base) {
  uint8_t value = 0;
  const char *end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, value, base);
  if (result.ec != std::errc{} || result.ptr != end)
    return std::nullopt;
  return value;
}

std::optional<uint8_t> parse_key(std::string_view name) {
  if (name.size() == 1) {
    if (const auto usage = letter_or_digit(static_cast<uint8_t>(name[0])))
      return usage;
  }
  if (name.starts_with("0x"))
    return parse_number(name.substr(2), 16);
  if (name.starts_with('f')) {
    const auto number = parse_number(name.substr(1), 10);
    if (number && *number >= 1 && *number <= 12)
      return static_cast<uint8_t>(0x3A + *number - 1);
  }
  return find_named(KEYS, name);
}

}  // namespace

std::optional<std::vector<KeyStroke>> text_to_strokes(std::string_view text, Layout layout) {
  std::vector<KeyStroke> strokes;
  strokes.reserve(text.size());
  size_t position = 0;
  while (position < text.size()) {
    const auto character = next_character(text, position);
    if (!character)
      return std::nullopt;
    if (*character == U'\r')
      continue;
    const auto symbol = find_character(*character, layout);
    if (!symbol)
      return std::nullopt;
    strokes.push_back(symbol->stroke);
    if (symbol->dead)
      strokes.push_back({0, SPACE});
  }
  return strokes;
}

std::optional<KeyStroke> parse_combo(std::string_view combo) {
  std::string lower;
  for (const char character : combo) {
    if (character != ' ')
      lower.push_back(character >= 'A' && character <= 'Z' ? static_cast<char>(character + 32) : character);
  }
  std::string_view rest = lower;
  KeyStroke stroke{0, 0};
  while (true) {
    const size_t plus = rest.find('+');
    const std::string_view name = rest.substr(0, plus);
    if (const auto modifier = find_named(MODIFIERS, name)) {
      stroke.modifiers |= *modifier;
    } else if (const auto usage = parse_key(name); usage && stroke.usage == 0) {
      stroke.usage = *usage;
    } else {
      return std::nullopt;
    }
    if (plus == std::string_view::npos)
      return stroke;
    rest.remove_prefix(plus + 1);
  }
}

}  // namespace esphome::hid_device

#endif  // USE_HID_DEVICE_KEYBOARD
