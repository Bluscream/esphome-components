#pragma once
#include "esphome/core/defines.h"
#ifdef USE_HID_DEVICE_BLE

#include <esp_gap_ble_api.h>
#include <esp_gatts_api.h>

#include <vector>

#include "esphome/components/esp32_ble/ble.h"
#include "transport.h"

namespace esphome::hid_device {

// HID over GATT, on top of ESPHome's esp32_ble. Built attribute by attribute with esp_ble_gatts calls:
// ESPHome's own server cannot hold several characteristics with the same UUID, and ESP-IDF's esp_hid
// waits for events that ESPHome delivers from the very loop it would block.
class BleTransport : public Transport, public Parented<esp32_ble::ESP32BLE> {
 public:
  void set_report_map(const uint8_t *data, uint16_t size) { this->report_map_ = {data, size}; }
  void set_identity(uint16_t vendor, uint16_t product, uint16_t version, uint16_t appearance);
  void add_report(uint8_t id, uint8_t type, uint8_t size) { this->reports_.push_back({id, type, size, 0}); }
  void set_passkey(uint32_t passkey) {
    this->passkey_ = passkey;
    this->has_passkey_ = true;
  }

  bool setup() override;
  void loop() override;
  void dump_config() override;
  bool is_connected() const override { return this->secured_ && this->listening_; }
  bool ready(Function function) override;
  uint32_t session() const override { return this->sessions_; }
  void shutdown() override { this->reconnect(); }
  bool send(const Report &report) override;
  void reconnect() override;

  // Accept one new computer within the given time. Without a paired computer this is always allowed.
  void allow_pairing(uint32_t duration_ms);
  // Forget all paired computers.
  void unpair_all();

  void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param);
  void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);
  void ble_before_disabled_event_handler();

 protected:
  enum class Kind : uint8_t { SERVICE, CHARACTERISTIC, DESCRIPTOR, START };
  struct Attribute {
    Kind kind;
    uint8_t properties;
    uint16_t uuid;
    esp_gatt_perm_t permissions;
    Bytes value;
    uint16_t max_size;
    int8_t report;  // index into reports_, or -1
  };
  struct ReportEntry {
    uint8_t id;
    uint8_t type;  // 1 input, 2 output
    uint8_t size;
    uint16_t handle;
  };

  void plan_attributes_();
  void add_service_(uint16_t uuid);
  void add_characteristic_(uint16_t uuid, uint8_t properties, Bytes value, uint16_t max_size, int8_t report = -1);
  void create_next_();
  void on_authenticated_(const esp_ble_auth_cmpl_t &result);
  bool may_pair_() const;

  Bytes report_map_{};
  uint8_t pnp_id_[7]{};
  std::vector<ReportEntry> reports_;
  std::vector<Attribute> attributes_;
  size_t next_attribute_{0};
  esp_bd_addr_t peer_{};
  uint32_t passkey_{0};
  uint32_t pairing_until_{0};
  uint32_t sent_at_{0};
  uint16_t appearance_{0};
  uint16_t service_handle_{0};
  uint16_t connection_{0};
  uint32_t sessions_{0};
  int known_bonds_{0};
  esp_gatt_if_t gatts_if_{ESP_GATT_IF_NONE};
  bool has_passkey_{false};
  bool registered_{false};
  bool advertising_{false};
  bool pairing_open_{false};
  bool linked_{false};
  bool secured_{false};
  bool listening_{false};  // the computer has subscribed to the reports
  bool congested_{false};
  bool in_flight_{false};
};

}  // namespace esphome::hid_device

#endif  // USE_HID_DEVICE_BLE
