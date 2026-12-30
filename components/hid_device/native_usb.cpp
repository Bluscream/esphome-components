#include "native_usb.h"
#ifdef USE_HID_DEVICE_NATIVE_USB

#include <algorithm>
#include <cstring>

#include "class/hid/hid_device.h"
#include "device/usbd_pvt.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "tinyusb_default_config.h"

namespace esphome::hid_device {

static const char *const TAG = "hid_device.usb";

static NativeUsbTransport *active = nullptr;  // NOLINT: TinyUSB callbacks have no user argument

#ifdef USE_HID_DEVICE_PAD_XINPUT
// Wired Xbox 360 controller: a vendor-specific interface that TinyUSB has no driver for. Layout checked
// against WikDra/esp32-hid-gamepad-bridge (MIT), which was tested with Windows, and Linux' xpad driver.
namespace xinput {

static constexpr size_t PACKET_SIZE = 32;
CFG_TUD_MEM_SECTION CFG_TUD_MEM_ALIGN static uint8_t in_buffer[PACKET_SIZE];
CFG_TUD_MEM_SECTION CFG_TUD_MEM_ALIGN static uint8_t out_buffer[PACKET_SIZE];
static std::atomic<uint8_t> in_endpoint{0};
static uint8_t out_endpoint = 0;

static void init() {}
static bool deinit() { return true; }
static void reset(uint8_t /*rhport*/) { in_endpoint = 0; }

static uint16_t open(uint8_t rhport, const tusb_desc_interface_t *descriptor, uint16_t max_length) {
  if (descriptor->bInterfaceClass != 0xFF || descriptor->bInterfaceSubClass != 0x5D ||
      descriptor->bInterfaceProtocol != 0x01)
    return 0;
  const auto *at = reinterpret_cast<const uint8_t *>(descriptor);
  const auto *begin = at;
  at = tu_desc_next(at);  // interface
  at = tu_desc_next(at);  // vendor descriptor
  uint8_t in = 0;
  for (uint8_t i = 0; i < descriptor->bNumEndpoints; i++) {
    const auto *endpoint = reinterpret_cast<const tusb_desc_endpoint_t *>(at);
    if (!usbd_edpt_open(rhport, endpoint))
      return 0;
    if ((endpoint->bEndpointAddress & 0x80) != 0) {
      in = endpoint->bEndpointAddress;
    } else {
      out_endpoint = endpoint->bEndpointAddress;
    }
    at = tu_desc_next(at);
  }
  const auto length = static_cast<uint16_t>(at - begin);
  if (length > max_length)
    return 0;
  usbd_edpt_xfer(rhport, out_endpoint, out_buffer, PACKET_SIZE, false);
  in_endpoint = in;
  return length;
}

static bool control(uint8_t /*rhport*/, uint8_t stage, const tusb_control_request_t * /*request*/) {
  return stage != CONTROL_STAGE_SETUP;  // a wired pad has nothing to answer
}

static bool transferred(uint8_t rhport, uint8_t endpoint, xfer_result_t /*result*/, uint32_t /*size*/) {
  // Rumble and LED packets are taken and ignored; the host expects them to be accepted.
  if (endpoint == out_endpoint)
    usbd_edpt_xfer(rhport, out_endpoint, out_buffer, PACKET_SIZE, false);
  return true;
}

static const usbd_class_driver_t DRIVER = {
    .name = "XINPUT",
    .init = init,
    .deinit = deinit,
    .reset = reset,
    .open = open,
    .control_xfer_cb = control,
    .xfer_cb = transferred,
    .xfer_isr = nullptr,
    .sof = nullptr,
};

static bool ready() {
  const uint8_t endpoint = in_endpoint;
  return endpoint != 0 && !usbd_edpt_busy(0, endpoint);
}

static bool send(const uint8_t *data, size_t size) {
  const uint8_t endpoint = in_endpoint;
  if (endpoint == 0 || !usbd_edpt_claim(0, endpoint))
    return false;
  std::memcpy(in_buffer, data, size);
  if (usbd_edpt_xfer(0, endpoint, in_buffer, static_cast<uint16_t>(size), false))
    return true;
  usbd_edpt_release(0, endpoint);
  return false;
}

}  // namespace xinput
#endif  // USE_HID_DEVICE_PAD_XINPUT

bool NativeUsbTransport::setup() {
  active = this;
  if (this->configured_names_[2][0] == '\0') {
    uint8_t mac[6];
    get_mac_address_raw(mac);
    format_hex_to(this->serial_, sizeof(this->serial_), mac, sizeof(mac));
    this->configured_names_[2] = this->serial_;
    this->use_configured_name_(2);
  }
  if (!this->load_(this->variants_[0]))
    return false;

  tinyusb_config_t config = TINYUSB_DEFAULT_CONFIG();
  config.port = TINYUSB_PORT_FULL_SPEED_0;
  config.descriptor.device = reinterpret_cast<const tusb_desc_device_t *>(this->device_);
  config.descriptor.string = this->strings_;
  config.descriptor.string_count = static_cast<int>(std::size(this->strings_));
  config.descriptor.full_speed_config = this->config_;
  config.event_cb = NativeUsbTransport::on_event_;
  config.event_arg = this;
  const esp_err_t error = tinyusb_driver_install(&config);
  if (error != ESP_OK)
    ESP_LOGE(TAG, "Starting USB failed: %s", esp_err_to_name(error));
  return error == ESP_OK;
}

// Runs on the USB task.
void NativeUsbTransport::on_event_(tinyusb_event_t *event, void *arg) {
  if (event->id == TINYUSB_EVENT_ATTACHED)
    static_cast<NativeUsbTransport *>(arg)->sessions_++;
}

void NativeUsbTransport::dump_config() {
  const auto *device = reinterpret_cast<const tusb_desc_device_t *>(this->device_);
  ESP_LOGCONFIG(TAG, "  USB hardware: %04X:%04X, %u interfaces", device->idVendor, device->idProduct,
                this->config_[4]);
}

void NativeUsbTransport::shutdown() { tud_disconnect(); }

void NativeUsbTransport::set_attached_(bool attached) {
  if (attached) {
    tud_connect();
  } else {
    tud_disconnect();
  }
}

bool NativeUsbTransport::load_(const UsbVariant &variant) {
  if (variant.device.size != sizeof(this->device_) || variant.config.size > sizeof(this->config_))
    return false;
  this->make_device_(variant, this->device_);
  std::memcpy(this->config_, variant.config.data, variant.config.size);
  this->current_ = &variant;
  return true;
}

void NativeUsbTransport::loop() {
  UsbTransport::loop();
  if (!tud_suspended())
    this->wake_requested_ = false;
}

bool NativeUsbTransport::ready(Function function) {
  if (!this->accepts_input())
    return false;
  if (tud_suspended()) {
    // Input wakes a sleeping computer if it allowed that, once per sleep.
    if (!this->wake_requested_) {
      this->wake_requested_ = true;
      tud_remote_wakeup();
    }
    return false;
  }
#ifdef USE_HID_DEVICE_PAD_XINPUT
  if (function == Function::GAMEPAD && this->pad_ == PadFormat::XINPUT)
    return xinput::ready();
#endif
#if CFG_TUD_HID > 0
  return tud_hid_n_ready(this->route_(function).interface);
#else
  return false;
#endif
}

bool NativeUsbTransport::send(const Report &report) {
#ifdef USE_HID_DEVICE_PAD_XINPUT
  if (report.function == Function::GAMEPAD && this->pad_ == PadFormat::XINPUT)
    return xinput::send(report.data, report.size);
#endif
#if CFG_TUD_HID > 0
  const Route &route = this->route_(report.function);
  uint16_t size = report.size;
  // A mouse in the boot protocol has no wheel. Interfaces with report ids have no boot protocol.
  if (report.function == Function::MOUSE && route.report_id == 0 &&
      tud_hid_n_get_protocol(route.interface) == HID_PROTOCOL_BOOT)
    size = 3;
  return tud_hid_n_report(route.interface, route.report_id, report.data, size);
#else
  return false;
#endif
}

}  // namespace esphome::hid_device

using esphome::hid_device::active;

extern "C" {

#if CFG_TUD_HID > 0
const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance) { return active->current().reports[instance].data; }

uint16_t tud_hid_get_report_cb(uint8_t /*instance*/, uint8_t report_id, hid_report_type_t type, uint8_t *buffer,
                               uint16_t size) {
#ifdef USE_HID_DEVICE_PAD_DS4
  // Linux and Steam read these before they accept a DualShock 4. The lengths exclude the report id.
  if (type == HID_REPORT_TYPE_FEATURE) {
    std::memset(buffer, 0, size);
    if (report_id == 0x12 && size >= 15) {  // the pad's Bluetooth address, last byte first
      uint8_t mac[6];
      esphome::get_mac_address_raw(mac);
      std::reverse_copy(std::begin(mac), std::end(mac), buffer);
      return 15;
    }
    if (report_id == 0x02 && size >= 36) {
      // Calibration: bias 0; gyro +/-8192 at 540 degrees per second; accelerometer +/-8192 at 1 g.
      static constexpr int16_t VALUES[] = {0,    0,   0,    8192,  -8192, 8192,  -8192, 8192, -8192,
                                           540,  540, 8192, -8192, 8192,  -8192, 8192,  -8192};
      std::memcpy(buffer, VALUES, sizeof(VALUES));
      return 36;
    }
    if (report_id == 0xA3 && size >= 48) {  // hardware and firmware version
      buffer[34] = 0x00;
      buffer[35] = 0x01;
      buffer[40] = 0x07;
      return 48;
    }
  }
#endif
  return 0;
}

// Keyboard LEDs, rumble and lights are accepted and ignored.
void tud_hid_set_report_cb(uint8_t /*instance*/, uint8_t /*report_id*/, hid_report_type_t /*type*/,
                           const uint8_t * /*buffer*/, uint16_t /*size*/) {}
#endif  // CFG_TUD_HID

#ifdef USE_HID_DEVICE_PAD_XINPUT
const usbd_class_driver_t *usbd_app_driver_get_cb(uint8_t *count) {
  *count = 1;
  return &esphome::hid_device::xinput::DRIVER;
}

const uint8_t *tud_descriptor_bos_cb() { return active->current().bos.data; }

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, const tusb_control_request_t *request) {
  if (stage != CONTROL_STAGE_SETUP)
    return true;
  const auto &set = active->current().microsoft;
  if (set.data == nullptr || request->bRequest != USE_HID_DEVICE_XINPUT_VENDOR_CODE || request->wIndex != 7)
    return false;
  return tud_control_xfer(rhport, request, const_cast<uint8_t *>(set.data), set.size);
}
#endif  // USE_HID_DEVICE_PAD_XINPUT
}

#endif  // USE_HID_DEVICE_NATIVE_USB
