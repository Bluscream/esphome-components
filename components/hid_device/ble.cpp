#include "ble.h"
#ifdef USE_HID_DEVICE_BLE

#include <algorithm>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::hid_device {

static const char *const TAG = "hid_device.ble";

static constexpr uint16_t APP_ID = 0x4844;
static constexpr uint16_t SERVICE_DEVICE_INFORMATION = 0x180A;
static constexpr uint16_t SERVICE_BATTERY = 0x180F;
static constexpr uint16_t SERVICE_HID = 0x1812;
static constexpr uint16_t REPORT_REFERENCE = 0x2908;
static constexpr uint16_t CLIENT_CONFIGURATION = 0x2902;
static constexpr uint8_t REPORT_INPUT = 1;
// A notification is confirmed within one connection interval; do not wait forever for a lost event.
static constexpr uint32_t CONFIRM_TIMEOUT_MS = 500;

static const uint8_t HID_INFORMATION[] = {0x11, 0x01, 0x00, 0x03};  // HID 1.11, wakes the host
static const uint8_t REPORT_PROTOCOL[] = {1};
static const uint8_t BATTERY_LEVEL[] = {100};
static const uint8_t ZERO[] = {0, 0};
static const uint8_t MANUFACTURER[] = {'E', 'S', 'P', 'H', 'o', 'm', 'e'};

void BleTransport::set_identity(uint16_t vendor, uint16_t product, uint16_t version, uint16_t appearance) {
  const uint8_t id[] = {2,  // the vendor number is one of USB
                        static_cast<uint8_t>(vendor),  static_cast<uint8_t>(vendor >> 8),
                        static_cast<uint8_t>(product), static_cast<uint8_t>(product >> 8),
                        static_cast<uint8_t>(version), static_cast<uint8_t>(version >> 8)};
  std::copy(std::begin(id), std::end(id), this->pnp_id_);
  this->appearance_ = appearance;
}

bool BleTransport::setup() {
  this->plan_attributes_();
  return true;
}

void BleTransport::add_service_(uint16_t uuid) {
  if (!this->attributes_.empty())
    this->attributes_.push_back({Kind::START, 0, 0, 0, {}, 0, -1});
  this->attributes_.push_back({Kind::SERVICE, 0, uuid, 0, {}, 0, -1});
}

void BleTransport::add_characteristic_(uint16_t uuid, uint8_t properties, Bytes value, uint16_t max_size,
                                       int8_t report) {
  // Everything needs an encrypted link: whoever may read the reports sees what is typed.
  const esp_gatt_perm_t read = this->has_passkey_ ? ESP_GATT_PERM_READ_ENC_MITM : ESP_GATT_PERM_READ_ENCRYPTED;
  const esp_gatt_perm_t write = this->has_passkey_ ? ESP_GATT_PERM_WRITE_ENC_MITM : ESP_GATT_PERM_WRITE_ENCRYPTED;
  esp_gatt_perm_t permissions = 0;
  if ((properties & (ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_NOTIFY)) != 0)
    permissions |= read;
  if ((properties & (ESP_GATT_CHAR_PROP_BIT_WRITE | ESP_GATT_CHAR_PROP_BIT_WRITE_NR)) != 0)
    permissions |= write;
  this->attributes_.push_back({Kind::CHARACTERISTIC, properties, uuid, permissions, value, max_size, report});
  if ((properties & ESP_GATT_CHAR_PROP_BIT_NOTIFY) != 0) {
    this->attributes_.push_back({Kind::DESCRIPTOR, 0, CLIENT_CONFIGURATION,
                                 static_cast<esp_gatt_perm_t>(read | write), {ZERO, 2}, 2, -1});
  }
}

void BleTransport::plan_attributes_() {
  constexpr uint8_t read = ESP_GATT_CHAR_PROP_BIT_READ;
  constexpr uint8_t notify = ESP_GATT_CHAR_PROP_BIT_NOTIFY;
  constexpr uint8_t write = ESP_GATT_CHAR_PROP_BIT_WRITE;
  constexpr uint8_t write_no_response = ESP_GATT_CHAR_PROP_BIT_WRITE_NR;

  this->add_service_(SERVICE_DEVICE_INFORMATION);
  this->add_characteristic_(0x2A29, read, {MANUFACTURER, sizeof(MANUFACTURER)}, sizeof(MANUFACTURER));
  this->add_characteristic_(0x2A50, read, {this->pnp_id_, sizeof(this->pnp_id_)}, sizeof(this->pnp_id_));

  this->add_service_(SERVICE_BATTERY);
  this->add_characteristic_(0x2A19, read | notify, {BATTERY_LEVEL, 1}, 1);

  this->add_service_(SERVICE_HID);
  this->add_characteristic_(0x2A4A, read, {HID_INFORMATION, sizeof(HID_INFORMATION)}, sizeof(HID_INFORMATION));
  this->add_characteristic_(0x2A4B, read, this->report_map_, this->report_map_.size);
  this->add_characteristic_(0x2A4C, write_no_response, {ZERO, 1}, 1);
  this->add_characteristic_(0x2A4E, read | write_no_response, {REPORT_PROTOCOL, 1}, 1);
  for (size_t i = 0; i < this->reports_.size(); i++) {
    const auto &report = this->reports_[i];
    const bool input = report.type == REPORT_INPUT;
    this->add_characteristic_(0x2A4D, input ? (read | notify) : (read | write | write_no_response), {ZERO, 1},
                              report.size, static_cast<int8_t>(i));
    // Id and type are the first two bytes of the entry.
    const auto permission = this->has_passkey_ ? ESP_GATT_PERM_READ_ENC_MITM : ESP_GATT_PERM_READ_ENCRYPTED;
    this->attributes_.push_back({Kind::DESCRIPTOR, 0, REPORT_REFERENCE, permission, {&report.id, 2}, 2, -1});
  }
  this->attributes_.push_back({Kind::START, 0, 0, 0, {}, 0, -1});
}

void BleTransport::loop() {
  if (this->pairing_open_ && static_cast<int32_t>(millis() - this->pairing_until_) >= 0) {
    this->pairing_open_ = false;
    ESP_LOGI(TAG, "Pairing closed");
  }
  if (this->registered_ || !this->parent_->is_active())
    return;
  this->registered_ = true;

  // ESPHome's io_capability and auth_req_mode are settings for all of Bluetooth; a passkey needs these.
  auto authentication = static_cast<esp_ble_auth_req_t>(this->has_passkey_ ? ESP_LE_AUTH_REQ_SC_MITM_BOND
                                                                           : ESP_LE_AUTH_REQ_SC_BOND);
  esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &authentication, sizeof(authentication));
  auto capability = static_cast<esp_ble_io_cap_t>(this->has_passkey_ ? ESP_IO_CAP_OUT : ESP_IO_CAP_NONE);
  esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &capability, sizeof(capability));
  uint8_t keys = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
  esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &keys, sizeof(keys));
  esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &keys, sizeof(keys));
  // Without this, a stranger can claim to have no display and skip the passkey, or not to store keys.
  uint8_t strict = ESP_BLE_ONLY_ACCEPT_SPECIFIED_AUTH_ENABLE;
  esp_ble_gap_set_security_param(ESP_BLE_SM_ONLY_ACCEPT_SPECIFIED_SEC_AUTH, &strict, sizeof(strict));
  if (this->has_passkey_)
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_STATIC_PASSKEY, &this->passkey_, sizeof(this->passkey_));

  this->known_bonds_ = esp_ble_get_bond_device_num();
  const esp_err_t error = esp_ble_gatts_app_register(APP_ID);
  if (error != ESP_OK)
    ESP_LOGE(TAG, "Registering the HID service failed: %s", esp_err_to_name(error));
}

void BleTransport::create_next_() {
  if (this->next_attribute_ >= this->attributes_.size())
    return;
  const Attribute &attribute = this->attributes_[this->next_attribute_++];
  esp_bt_uuid_t uuid{.len = ESP_UUID_LEN_16, .uuid = {.uuid16 = attribute.uuid}};
  esp_attr_value_t value{.attr_max_len = attribute.max_size,
                         .attr_len = attribute.value.size,
                         .attr_value = const_cast<uint8_t *>(attribute.value.data)};
  esp_attr_control_t control{.auto_rsp = ESP_GATT_AUTO_RSP};
  esp_err_t error = ESP_OK;
  switch (attribute.kind) {
    case Kind::SERVICE: {
      esp_gatt_srvc_id_t service{.id = {.uuid = uuid, .inst_id = 0}, .is_primary = true};
      uint16_t handles = 1;
      for (size_t i = this->next_attribute_; this->attributes_[i].kind != Kind::START; i++)
        handles += this->attributes_[i].kind == Kind::CHARACTERISTIC ? 2 : 1;
      error = esp_ble_gatts_create_service(this->gatts_if_, &service, handles);
      break;
    }
    case Kind::CHARACTERISTIC:
      error = esp_ble_gatts_add_char(this->service_handle_, &uuid, attribute.permissions, attribute.properties,
                                     &value, &control);
      break;
    case Kind::DESCRIPTOR:
      error = esp_ble_gatts_add_char_descr(this->service_handle_, &uuid, attribute.permissions, &value, &control);
      break;
    case Kind::START:
      error = esp_ble_gatts_start_service(this->service_handle_);
      break;
  }
  if (error != ESP_OK)
    ESP_LOGE(TAG, "Creating attribute 0x%04X failed: %s", attribute.uuid, esp_err_to_name(error));
}

void BleTransport::gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                                       esp_ble_gatts_cb_param_t *param) {
  if (event == ESP_GATTS_REG_EVT) {
    if (param->reg.app_id != APP_ID)
      return;
    if (param->reg.status != ESP_GATT_OK) {
      ESP_LOGE(TAG, "The Bluetooth stack refused the HID service: %d", param->reg.status);
      return;
    }
    this->gatts_if_ = gatts_if;
    this->next_attribute_ = 0;
    this->create_next_();
    return;
  }
  if (gatts_if != this->gatts_if_)
    return;
  // This event answers the attribute before next_attribute_.
  const auto failed = [this](esp_gatt_status_t status) {
    if (status == ESP_GATT_OK)
      return false;
    ESP_LOGE(TAG, "Attribute 0x%04X failed: %d", this->attributes_[this->next_attribute_ - 1].uuid, status);
    return true;
  };
  switch (event) {
    case ESP_GATTS_CREATE_EVT:
      if (failed(param->create.status))
        return;
      this->service_handle_ = param->create.service_handle;
      this->create_next_();
      break;
    case ESP_GATTS_ADD_CHAR_EVT: {
      if (failed(param->add_char.status))
        return;
      const int8_t report = this->attributes_[this->next_attribute_ - 1].report;
      if (report >= 0)
        this->reports_[static_cast<size_t>(report)].handle = param->add_char.attr_handle;
      this->create_next_();
      break;
    }
    case ESP_GATTS_ADD_CHAR_DESCR_EVT:
      if (!failed(param->add_char_descr.status))
        this->create_next_();
      break;
    case ESP_GATTS_START_EVT:
      if (failed(param->start.status))
        return;
      if (this->next_attribute_ < this->attributes_.size()) {
        this->create_next_();
        return;
      }
      this->parent_->advertising_set_appearance(this->appearance_);
      this->parent_->advertising_add_service_uuid(esp32_ble::ESPBTUUID::from_uint16(SERVICE_HID));
      this->parent_->advertising_start();
      this->advertising_ = true;
      ESP_LOGD(TAG, "Ready for a computer");
      break;
    case ESP_GATTS_CONNECT_EVT:
      if (param->connect.link_role != 1)
        return;  // a connection this device opened, for example of the Bluetooth proxy
      if (this->linked_) {
        esp_ble_gatts_close(gatts_if, param->connect.conn_id);
        return;
      }
      this->linked_ = true;
      this->connection_ = param->connect.conn_id;
      std::memcpy(this->peer_, param->connect.remote_bda, sizeof(this->peer_));
      this->sessions_++;
      // Pairing that we ask for starts without a security request, which is where strangers are refused.
      // A computer that is already paired encrypts the connection by itself.
      if (this->may_pair_())
        esp_ble_set_encryption(this->peer_, this->has_passkey_ ? ESP_BLE_SEC_ENCRYPT_MITM : ESP_BLE_SEC_ENCRYPT_NO_MITM);
      break;
    case ESP_GATTS_DISCONNECT_EVT:
      if (!this->linked_ || param->disconnect.conn_id != this->connection_)
        return;
      this->linked_ = this->secured_ = this->listening_ = this->congested_ = this->in_flight_ = false;
      this->parent_->advertising_refresh();
      break;
    case ESP_GATTS_WRITE_EVT:
      // Two bytes are a subscription; those of the reports come after the first report in the table.
      if (param->write.len == 2 && (param->write.value[0] & 1) != 0 && !this->reports_.empty() &&
          param->write.handle > this->reports_.front().handle)
        this->listening_ = true;
      break;
    case ESP_GATTS_CONF_EVT:
      this->in_flight_ = false;
      break;
    case ESP_GATTS_CONGEST_EVT:
      this->congested_ = param->congest.congested;
      break;
    default:
      break;
  }
}

bool BleTransport::may_pair_() const { return this->known_bonds_ == 0 || this->pairing_open_; }

void BleTransport::gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  // Security events of every connection arrive here; all of them start with the peer's address.
  if (event != ESP_GAP_BLE_SEC_REQ_EVT && event != ESP_GAP_BLE_AUTH_CMPL_EVT)
    return;
  if (!this->linked_ || std::memcmp(param->ble_security.ble_req.bd_addr, this->peer_, sizeof(this->peer_)) != 0)
    return;
  if (event == ESP_GAP_BLE_SEC_REQ_EVT) {
    // Only a new pairing asks; the keys of a known computer are used without a question.
    const bool allowed = this->may_pair_();
    esp_ble_gap_security_rsp(this->peer_, allowed);
    if (!allowed) {
      ESP_LOGW(TAG, "Refused a new computer; allow it first with the action hid_device.allow_pairing");
      esp_ble_gap_disconnect(this->peer_);
    }
  } else {
    this->on_authenticated_(param->ble_security.auth_cmpl);
  }
}

void BleTransport::on_authenticated_(const esp_ble_auth_cmpl_t &result) {
  if (!result.success) {
    ESP_LOGW(TAG, "Pairing failed, reason 0x%x", result.fail_reason);
    this->secured_ = false;
    esp_ble_gap_disconnect(this->peer_);
    return;
  }
  const int bonds = esp_ble_get_bond_device_num();
  const uint8_t required = ESP_LE_AUTH_BOND | (this->has_passkey_ ? ESP_LE_AUTH_REQ_MITM : 0);
  const bool fresh = bonds > this->known_bonds_;
  if ((result.auth_mode & required) != required || (fresh && !this->may_pair_())) {
    ESP_LOGW(TAG, "Refused a computer that did not pair as required");
    esp_ble_remove_bond_device(this->peer_);
    esp_ble_gap_disconnect(this->peer_);
    return;
  }
  if (fresh)
    this->pairing_open_ = false;
  // A new computer still has to look at the device. A known one may rely on its old subscriptions.
  this->listening_ = this->listening_ || !fresh;
  this->known_bonds_ = bonds;
  this->secured_ = true;
  this->in_flight_ = this->congested_ = false;
  // 7.5 to 15 ms between reports, and a computer that vanishes is noticed after 4 seconds.
  esp_ble_conn_update_params_t parameters{};
  std::memcpy(parameters.bda, this->peer_, sizeof(this->peer_));
  parameters.min_int = 6;
  parameters.max_int = 12;
  parameters.latency = 0;
  parameters.timeout = 400;
  esp_ble_gap_update_conn_params(&parameters);
}

void BleTransport::ble_before_disabled_event_handler() {
  this->registered_ = this->linked_ = this->secured_ = this->listening_ = false;
  this->gatts_if_ = ESP_GATT_IF_NONE;
  if (this->advertising_) {
    this->advertising_ = false;
    this->parent_->advertising_remove_service_uuid(esp32_ble::ESPBTUUID::from_uint16(SERVICE_HID));
    this->parent_->advertising_stop();
  }
}

bool BleTransport::ready(Function /*function*/) {
  if (this->in_flight_ && millis() - this->sent_at_ > CONFIRM_TIMEOUT_MS)
    this->in_flight_ = false;
  return this->is_connected() && !this->congested_ && !this->in_flight_;
}

bool BleTransport::send(const Report &report) {
  const uint8_t id = this->route_(report.function).report_id;
  const auto entry = std::find_if(this->reports_.begin(), this->reports_.end(), [id](const ReportEntry &candidate) {
    return candidate.id == id && candidate.type == REPORT_INPUT;
  });
  if (entry == this->reports_.end())
    return true;
  const esp_err_t error =
      esp_ble_gatts_send_indicate(this->gatts_if_, this->connection_, entry->handle, report.size,
                                  const_cast<uint8_t *>(report.data), false);
  if (error != ESP_OK)
    return false;
  this->in_flight_ = true;
  this->sent_at_ = millis();
  return true;
}

void BleTransport::reconnect() {
  if (this->linked_)
    esp_ble_gap_disconnect(this->peer_);
}

void BleTransport::allow_pairing(uint32_t duration_ms) {
  this->pairing_open_ = true;
  this->pairing_until_ = millis() + duration_ms;
  ESP_LOGI(TAG, "A new computer may pair now");
  // Only one computer can be connected, so make room for the new one.
  this->reconnect();
}

void BleTransport::unpair_all() {
  int count = esp_ble_get_bond_device_num();
  std::vector<esp_ble_bond_dev_t> bonds(static_cast<size_t>(std::max(count, 0)));
  if (count <= 0 || esp_ble_get_bond_device_list(&count, bonds.data()) != ESP_OK)
    return;
  for (int i = 0; i < count; i++)
    esp_ble_remove_bond_device(bonds[static_cast<size_t>(i)].bd_addr);
  this->known_bonds_ = 0;
  this->reconnect();
}

void BleTransport::dump_config() {
  ESP_LOGCONFIG(TAG, "  Bluetooth LE: %d paired, passkey: %s", this->known_bonds_, YESNO(this->has_passkey_));
}

}  // namespace esphome::hid_device

#endif  // USE_HID_DEVICE_BLE
