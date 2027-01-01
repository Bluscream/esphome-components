#include "../../components/hid_device/keymap.h"

#include "check.h"

using namespace esphome::hid_device;
using Strokes = std::vector<KeyStroke>;

int main() {
  CHECK((text_to_strokes("aZ1\n", Layout::US) == Strokes{{0, 0x04}, {MOD_SHIFT, 0x1D}, {0, 0x1E}, {0, 0x28}}));
  CHECK((text_to_strokes("yZ/", Layout::DE) == Strokes{{0, 0x1D}, {MOD_SHIFT, 0x1C}, {MOD_SHIFT, 0x24}}));
  CHECK((text_to_strokes("ä€", Layout::DE) == Strokes{{0, 0x34}, {MOD_ALTGR, 0x08}}));
  CHECK((text_to_strokes("^", Layout::DE) == Strokes{{0, 0x35}, {0, 0x2C}}));
  CHECK(!text_to_strokes("ä", Layout::US));
  CHECK(!text_to_strokes("a\xC3", Layout::DE));
  for (char character = ' '; character < 0x7F; character++) {
    CHECK(text_to_strokes(std::string(1, character), Layout::US));
    CHECK(text_to_strokes(std::string(1, character), Layout::DE));
  }

  CHECK((parse_combo("F11") == KeyStroke{0, 0x44}));
  CHECK((parse_combo("ctrl + alt + delete") == KeyStroke{MOD_CTRL | MOD_ALT, 0x4C}));
  CHECK((parse_combo("win") == KeyStroke{MOD_GUI, 0}));
  CHECK((parse_combo("0x29") == KeyStroke{0, 0x29}));
  CHECK((parse_combo("f") == KeyStroke{0, 0x09}));
  CHECK(!parse_combo("f13"));
  CHECK(!parse_combo("a+b"));
  CHECK(!parse_combo(""));
  CHECK(!parse_combo("ctrl+"));
  CHECK(!parse_combo("bogus"));
  // Right Ctrl has no name: together with Scroll Lock it can crash Windows.
  for (const char *name : {"rctrl", "right_ctrl", "rightctrl", "ctrl_r"})
    CHECK(!parse_combo(name));
  CHECK((parse_combo("ctrl+scrolllock") == KeyStroke{MOD_CTRL, 0x47}));
  std::puts("keymap: all tests passed");
}
