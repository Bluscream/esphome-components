# hid_device: keyboard, mouse and gamepad for a computer, from ESPHome

An ESPHome external component. The ESP is plugged into (or paired with) a computer and acts as its
keyboard, mouse, media keys and gamepad; Home Assistant or automations on the device decide what it
does. You choose one connection and the functions you need, and only those are compiled in.

> **Status: early.** Tried on a classic ESP32 (`soft_usb`): typing in Windows 11, and keyboard and mouse in the
> BIOS of an MSI board, including the way into the BIOS and the boot menu. Behind a USB hub the connection
> still drops for a moment every few minutes. GRUB and all other chips and transports are not yet tested on
> real hardware.

## What works where

| | ESP8266 (D1 mini) | classic ESP32 | ESP32-S2 | ESP32-S3 | ESP32-C3 |
|---|---|---|---|---|---|
| Transport | `soft_usb` | `soft_usb` or `ble` | `usb` | `usb`, `ble` or both | `ble` |
| Keyboard, mouse, media keys | yes | yes | yes | yes | yes |
| Gamepad `generic` (DirectInput) | yes | yes | yes | yes | yes |
| Gamepad `xbox` (XInput) | no | `ble` only | yes | yes | yes |
| Gamepad `playstation` | no | no | yes | `usb` only | no |
| BIOS, GRUB | yes | `soft_usb` only | yes | `usb` only | no |

What cannot work:

- **Bluetooth in the BIOS or in GRUB.** The computer has no Bluetooth stack there. Use a cable.
- **Xbox One and Series, PlayStation 4 and 5 consoles.** They accept third-party controllers only with a
  licensed security chip or key. The pads here are for computers. Other consoles are untested.
- **Xbox or PlayStation pads over `soft_usb`.** Low-speed USB carries 8 bytes per packet, these pads
  need 20 and 64.
- **An Xbox pad together with other functions over Bluetooth.** Windows only accepts it alone. Over
  `usb` the combination is possible.
- **Classic Bluetooth** is not offered. It would only add a wireless PlayStation pad on the classic
  ESP32.

### Room for functions

| Transport | Room |
|---|---|
| `soft_usb` | Two interfaces. A keyboard and a mouse that work in the BIOS take one each. Media keys and gamepad share one, and the mouse can join them with `bios: false`. |
| `usb` | Everything at once. |
| `ble` | Everything at once, except the Xbox pad (alone only). |

Combinations that do not fit are rejected by `esphome config` with an explanation.

## Configuration

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/Bluscream/esphome-components
    components: [hid_device]

hid_device:
  id: pc
  transport:
    type: usb          # usb, soft_usb or ble
  keyboard:
    layout: de         # us (default) or de; what the computer is set to
  mouse:
  media_keys:
  gamepad:
    type: xbox         # generic (default), xbox or playstation
  on_connect:
    - logger.log: "The computer is there"
```

Needs ESPHome 2026.12 or newer, and the ESP-IDF framework on the ESP32.

### Every option

A complete configuration with all keys of this component, for an ESP32-S3 that is a keyboard, mouse, media
keys and Xbox gamepad over USB and a second, wireless device over Bluetooth. Everything marked optional can
be left out; the values shown are the defaults unless the comment says otherwise.

<!-- complete-example -->
```yaml
hid_device:
  - id: pc                              # optional with one device; actions and entities refer to it
    transport:                          # required: how the ESP reaches the computer
      type: usb                         # usb: ESP32-S2/S3; soft_usb: ESP8266, classic ESP32; ble: Bluetooth
      transport_id: pc_usb              # optional; only the Bluetooth actions need the one of a ble transport
      name: "ESPHome HID"               # optional: product name the computer shows (usb, soft_usb)
      manufacturer: "ESPHome"           # optional: maker the computer shows (usb, soft_usb)
      serial_number: "0001"             # optional, example value; usb: MAC address, soft_usb: none
      # vendor_id: 0x303A               # optional: USB vendor number; default depends on the functions
      # product_id: 0x4004              # optional: USB product number; default depends on the functions
      # dm_pin: GPIO21                  # soft_usb only, optional: D- (white); ESP8266: GPIO4
      # dp_pin: GPIO22                  # soft_usb only, optional: D+ (green); ESP8266: GPIO5
      # pullup_pin: GPIO23              # soft_usb only, optional: 1.5 kOhm to D-; ESP8266: GPIO14
      # trace: false                    # soft_usb only, optional: log the first 64 packets, to find faults
    keyboard:                           # optional: be a keyboard
      layout: us                        # optional: us or de, what the computer is set to
    mouse:                              # optional: be a mouse
      bios: true                        # optional: false shares a USB interface, which some BIOSes ignore
    media_keys:                         # optional: volume, play/pause and so on
    gamepad:                            # optional: be a gamepad
      type: xbox                        # optional: generic (default), xbox or playstation
    key_delay: 20ms                     # optional: pause after each press and release, at most 1s
    release_on_network_loss: true       # optional: let go of everything when nobody can control it any more
    restart_on_network_loss: 2min       # optional, example value: restart the ESP when it has lost the network
                                        # or Home Assistant for that long, at least 1min; never by
                                        # default
    allow_unencrypted_api: false        # optional: true accepts an 'api:' without encryption (dangerous)
    on_connect:                         # optional: automation when a computer starts to use the device
      - logger.log: "The computer is there"
    on_disconnect:                      # optional: automation when the computer is gone
      - logger.log: "The computer is gone"

  - id: wireless
    transport:
      type: ble                         # needs 'esp32_ble:', which also sets the Bluetooth name
      transport_id: wireless_radio      # optional: for allow_pairing and unpair_all below
      ble_id: ble                       # optional: the 'esp32_ble:' to use
      passkey: 123456                   # optional, example value: number to type when pairing; none by default
    keyboard:

switch:
  - platform: hid_device                # optional: plug single functions in and out while running (USB only)
    hid_device_id: pc                   # optional with one hid_device
    keyboard:                           # each of the four is optional and takes all options of a switch
      name: "Virtual Keyboard"
    mouse:
      name: "Virtual Mouse"
    media_keys:
      name: "Virtual Media Keys"
    gamepad:
      name: "Virtual Gamepad"
    enter_bios:                         # optional: while on, press the keys that open a BIOS in turn
      name: "Enter BIOS"                # takes all options of a switch
      keys: [delete, f2, f1]            # optional: any keys or combinations
      press_every: 200ms                # optional: pause between two keys
      timeout: 5min                     # optional: switches itself off after this time, at most 1h
    enter_boot_menu:                    # optional: the same for the menu that chooses a drive to start from
      name: "Enter boot menu"
      keys: [f11]                       # optional, and press_every and timeout as above

text:
  - platform: hid_device                # optional: change the USB identity while running (USB only)
    hid_device_id: pc                   # optional with one hid_device
    vendor_id:                          # each of the five is optional and takes all options of a text
      name: "USB Vendor ID"             # 1 to 4 hexadecimal digits, such as 046D
    product_id:
      name: "USB Product ID"            # 1 to 4 hexadecimal digits
    manufacturer:
      name: "USB Manufacturer"
    product_name:                       # the 'name' of the transport
      name: "USB Product name"
    serial_number:
      name: "USB Serial number"

button:
  - platform: hid_device
    hid_device_id: pc                   # optional with one hid_device
    key_combos:                         # optional: buttons for keys; left empty it adds the common ones
      - ctrl+alt+delete                 # short form, named "Press Ctrl+Alt+Delete"
      - key: ctrl+shift+esc             # long form, takes all options of a button
        name: "Task Manager"            # optional
    media_keys:                         # optional: buttons for media keys; left empty the common ones
      - mute                            # short form, named "Media mute"
      - key: play_pause                 # long form, takes all options of a button
        name: "Play"                    # optional
    crash_windows:                      # optional: blue screen with a memory dump, see Buttons for keys
      name: "Crash Windows (save dump)" # disabled in Home Assistant unless disabled_by_default: false
    reset_identity:                     # optional: a button for the text fields above, back to the
                                        # configured values
      name: "Reset USB identity"
  # Every action of this component; on a button here, but usable in any automation.
  - platform: template
    name: "All actions"
    on_press:
      - hid_device.type:                # types a text
          id: pc                        # optional with one hid_device, as in all actions
          text: "Hello"                 # required
          layout: us                    # optional: us or de; default is the layout of the keyboard
      - hid_device.press: {id: pc, key: ctrl+a}             # presses and releases a key or combination
      - hid_device.key_down: {id: pc, key: shift}           # holds a key
      - hid_device.key_up: {id: pc, key: shift}             # lets go of it
      - hid_device.move: {id: pc, x: 10, y: -5, wheel: 0}   # moves the mouse; each value optional, default 0
      - hid_device.click: {id: pc, button: left}            # left (default), right, middle, back, forward
      - hid_device.mouse_down: {id: pc, button: left}       # holds a mouse button
      - hid_device.mouse_up: {id: pc, button: left}         # lets go of it
      - hid_device.media: {id: pc, key: mute}               # presses a media key, see Actions
      - hid_device.gamepad_press: {id: pc, button: a}       # presses a gamepad button, see Actions
      - hid_device.gamepad_down: {id: pc, button: a}        # holds a gamepad button
      - hid_device.gamepad_up: {id: pc, button: a}          # lets go of it
      - hid_device.gamepad_axis: {id: pc, axis: left_x, value: 50}  # -100 to 100, triggers 0 to 100
      - hid_device.release_all: pc      # lets go of everything and forgets what is still queued
      - hid_device.reconnect: pc        # like unplugging and plugging in
      - hid_device.allow_pairing:       # Bluetooth: lets a further computer pair
          id: wireless_radio            # the transport_id
          duration: 60s                 # optional: for how long
      - hid_device.unpair_all: wireless_radio               # Bluetooth: forgets all computers
      - if:
          condition:
            hid_device.is_connected: pc # whether a computer uses the device
          then:
            - logger.log: "Connected"

binary_sensor:
  - platform: hid_device                # optional: whether a computer uses the device
    hid_device_id: pc                   # optional with one hid_device
    name: "PC connected"
```

| Option | Default | Meaning |
|---|---|---|
| `transport` | required | See below. |
| `keyboard`, `mouse`, `media_keys`, `gamepad` | off | Leave out what you do not need. |
| `keyboard.layout` | `us` | Layout for `hid_device.type`. BIOS and GRUB normally use `us`. |
| `mouse.bios` | `true` | `false` saves an interface on `soft_usb`. |
| `key_delay` | `20ms` | Pause after each press and release. Raise it if a BIOS loses keys. |
| `release_on_network_loss` | `true` | Let go of everything when the network or the last API client is gone. |
| `restart_on_network_loss` | never | Restart the ESP when it had a network and API connection and lost either for this long, so also while Home Assistant itself restarts. Once per loss, and never while `enter_bios` or `enter_boot_menu` is on. |
| `allow_unencrypted_api` | `false` | See Security. |
| `on_connect`, `on_disconnect` | | A computer has started or stopped using the device. |

### `type: usb` (ESP32-S2, S3)

No wiring. On a board with two USB-C sockets, the one marked **USB** goes to the computer; the one
marked **UART** or **COM** is for power, logs and flashing. `logger: hardware_uart: UART0` is required.

Options: `name` and the others under [Identity](#identity).

### `type: soft_usb` (ESP8266, classic ESP32)

USB in software on three pins. Cut a USB-A cable:

| Wire | classic ESP32 | D1 mini |
|---|---|---|
| D- (white) | GPIO21 | D2 (GPIO4) |
| D+ (green) | GPIO22 | D1 (GPIO5) |
| GND (black) | GND | GND |
| 5 V (red) | **not connected** | **not connected** |
| 1.5 kOhm resistor | GPIO23 to GPIO21 | D5 (GPIO14) to D2 (GPIO4) |

The board needs its own power supply. Never connect the red wire while the board has another one.

Options: `dm_pin`, `dp_pin`, `pullup_pin`, `name` and the others under [Identity](#identity).

- **classic ESP32:** needs `cpu_frequency: 240MHz` and should have chip revision 3 or newer. The USB part takes the second processor core for
  itself, so ESPHome and Wi-Fi share the first. Bluetooth cannot run next to it.
- **ESP8266:** the processor is switched to 160 MHz. The USB part needs the GPIO interrupt for itself,
  so GPIO binary sensors need `use_interrupt: false`, and components that count or receive pulses cannot
  be used. USB and Wi-Fi share one core. Whether the answers to the computer are always in time is the
  main open question of this chip.

### `type: ble` (classic ESP32, C3, S3)

```yaml
esp32_ble:
  name: "My keyboard"

hid_device:
  id: pad
  transport:
    type: ble
    transport_id: pad_radio
    passkey: 123456      # optional, asked for when pairing
  gamepad:
    type: xbox
```

The first computer can pair at any time. After that, new ones are refused until
`hid_device.allow_pairing` is called. After changing the functions, remove the device from the computer's
Bluetooth list and pair again: Windows remembers the old description. One computer can be connected at a
time, so switch Bluetooth off on the old one while you pair another.

### Actions

All of them take an `id` when there is more than one `hid_device`, and lambdas for their values.

| Action | Options |
|---|---|
| `hid_device.type` | `text`, `layout` |
| `hid_device.press`, `key_down`, `key_up` | `key`: `f11`, `enter`, `ctrl+alt+delete`, `win`, or a HID usage such as `0x29` |
| `hid_device.move` | `x`, `y`, `wheel` (relative) |
| `hid_device.click`, `mouse_down`, `mouse_up` | `button`: `left`, `right`, `middle`, `back`, `forward` |
| `hid_device.media` | `key`: `play_pause`, `next`, `previous`, `stop`, `volume_up`, `volume_down`, `mute`, `brightness_up`, `brightness_down`, `calculator`, `browser_home`, `mail`, `sleep`, `power` |
| `hid_device.gamepad_press`, `gamepad_down`, `gamepad_up` | `button`: `a`, `b`, `x`, `y`, `lb`, `rb`, `back`, `start`, `guide`, `ls`, `rs`, `up`, `down`, `left`, `right` (also the PlayStation names `cross`, `circle`, `square`, `triangle`, `l1`, `r1`, `share`, `options`, `ps`, `l3`, `r3`) |
| `hid_device.gamepad_axis` | `axis`: `left_x`, `left_y`, `right_x`, `right_y` (-100 to 100, right and down positive), `left_trigger`, `right_trigger` (0 to 100); `value` |
| `hid_device.release_all` | |
| `hid_device.reconnect` | Like unplugging and plugging in. |
| `hid_device.allow_pairing` | `id` of the transport (`transport_id`), `duration` (default `60s`) |
| `hid_device.unpair_all` | `id` of the transport |

Condition: `hid_device.is_connected`. Binary sensor: `platform: hid_device`.

### Plugging functions in and out

```yaml
switch:
  - platform: hid_device
    keyboard:
      name: "Virtual Keyboard"
    mouse:
      name: "Virtual Mouse"
```

`keyboard`, `mouse`, `media_keys` and `gamepad` can each have a switch. Off means the computer no longer
has that device; with all of them off, the ESP looks unplugged. The state survives a restart, and the
default is on (`restore_mode` changes that).

A computer reads the description of a USB device only when it is plugged in, so every change unplugs the
whole ESP for half a second, including the functions that stay. Not available with `ble`: computers
remember what a paired device consists of.

### Buttons for keys

```yaml
button:
  - platform: hid_device
    key_combos:
```

Without a list this adds a button for each of `ctrl+alt+delete`, `ctrl+shift+esc`, `alt+tab`, `alt+f4`,
`shift+enter`, `shift+f10`, `ctrl+c`, `ctrl+v`, `win+d`, `win+l` and `win+r`. With a list, only its entries are
added: any combination or single key that `hid_device.press` accepts. Letters mean the key at that place
of a US keyboard, so on a German one `ctrl+z` has to be written `ctrl+y`.

`media_keys:` does the same for media keys. Without a list it adds `play_pause`, `previous`, `next`, `stop`, `mute`,
`volume_down` and `volume_up`.

`crash_windows:` adds a button for a hung Windows: it holds the right Ctrl key and presses Scroll Lock twice. Windows
then stops with a blue screen (`MANUALLY_INITIATED_CRASH`), saves a memory dump and restarts, and **all unsaved work is
lost**. This works only after setting the DWORD `CrashOnCtrlScroll` to 1 under
`HKLM\SYSTEM\CurrentControlSet\Services\kbdhid\Parameters` and restarting Windows. The button is disabled in Home Assistant
until you enable it there. Right Ctrl has no key name, so the actions do not send this by accident.

### Entering the BIOS or the boot menu

```yaml
switch:
  - platform: hid_device
    enter_bios:
      name: "Enter BIOS"
    enter_boot_menu:
      name: "Enter boot menu"
```

While on, `enter_bios` presses Delete, F2 and F1 in turn, and `enter_boot_menu` presses F11, which is right for MSI and
ASRock (often F12, F8, F9 or Esc elsewhere). They go on while the computer restarts, and need no network once they
are on. Switch one on, restart the computer, and switch it off when the BIOS or the menu is there. If you know the
right key for the BIOS of your computer, give only that one under `keys`: the others may do something once it is
open. HP computers need `f10`, which means "save and exit" in many others.

The keys are pressed in a running system as well. The switches go off by themselves after `timeout`, and when the
other one is switched on.

### Identity

What the USB device calls itself, under `transport:`. Names are plain ASCII with up to 30 characters.

| Option | Default |
|---|---|
| `vendor_id`, `product_id` | depends on the functions |
| `manufacturer` | `ESPHome` |
| `name` | `ESPHome HID` |
| `serial_number` | `usb`: the MAC address, `soft_usb`: none |

The same as fields that can be changed at any time. They take a few kilobytes, and nothing when left out:

```yaml
text:
  - platform: hid_device
    vendor_id:
      name: "USB Vendor ID"      # hexadecimal, such as 046D
    product_id:
      name: "USB Product ID"
    manufacturer:
      name: "USB Manufacturer"
    product_name:
      name: "USB Product name"
    serial_number:
      name: "USB Serial number"

button:
  - platform: hid_device
    reset_identity:
      name: "USB identity from the configuration"
```

A change replugs the device. An empty field, or the button, returns to the configuration. All functions of
one device share one identity. An Xbox or PlayStation pad is recognised by its numbers, so leave them alone
there. A maker's own software may expect more than the numbers and names.

[examples/hid_device](../../examples/hid_device/) has complete configurations, including actions for Home Assistant.

## Security

This device types on a computer. Treat its access like a key to that computer.

- `api:` without `encryption:` is refused unless `allow_unencrypted_api: true` is set.
- The component adds no buttons or text fields to the web page. If you add some yourself, give
  `web_server:` an `auth:`; the configuration check warns about a missing one.
- Typed text never appears in the log of this component. It does travel through Home Assistant: an
  automation trace there can contain it.
- Bluetooth is encrypted. The first computer to ask can pair; every further one is refused until you
  allow it. Without `passkey`, someone nearby at the moment of pairing could still get in between.
- `ota:` without a password lets anyone in the network install other firmware; the check warns about it.
- Everything is released when the computer, the network or the last API client disappears.

## Size

Not measured for every combination yet. On a classic ESP32 with Wi-Fi, encrypted API and a few more
entities, the image is about 940 kB with only the keyboard, and 990 kB with keyboard, mouse, media keys,
gamepad and ESPHome's web page.

## Tests

[tests/hid_device](../../tests/hid_device/) runs the USB engine against a simulated low-speed host (every bit,
with clock drift and jitter), and checks the descriptors of every combination of functions, the messages for
wrong configurations and the complete example above:

```sh
pip install esphome pytest
python -m pytest tests/hid_device
cmake -S tests/hid_device -B build/tests && cmake --build build/tests && ctest --test-dir build/tests
```

`esphome compile tests/hid_device/configs/NAME.yaml` builds one of the combinations.

## Origin and licences

Own work, with these templates. Their notices are in
[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

- [cnlohr/espusb](https://github.com/cnlohr/espusb): the idea and the wiring of software USB on the
  ESP8266. No code was taken over.
- [Mystfit/ESP32-BLE-CompositeHID](https://github.com/Mystfit/ESP32-BLE-CompositeHID) (MIT): the report
  descriptor of the Xbox Series X controller, read from a real one.
- [WikDra/esp32-hid-gamepad-bridge](https://github.com/WikDra/esp32-hid-gamepad-bridge) (MIT): how
  Windows recognises Xbox controllers over USB and Bluetooth.
- [awalol's DS4Dongle](https://github.com/snipem/DS4Dongle) (MIT): binding XInput next to other functions.

The device uses the USB numbers of Microsoft and Sony controllers when you choose these gamepads, because
systems recognise them by their number. That is fine for a device of your own, not for one you sell.
