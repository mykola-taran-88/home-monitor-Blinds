#pragma once
#include "commissioning.h"
#include "storage.h"
#include "override.h"
#include "lifecycle.h"
#include "output_watchdog.h"
#include "schedule_cache.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/cover/cover.h"
#include "esphome/components/output/float_output.h"
#include "esphome/components/output/binary_output.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/components/json/json_util.h"
#include <array>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <deque>
#include <mutex>
#include <mqtt_client.h>
#include <esp_websocket_client.h>
#include <esp_timer.h>
#include <esp_attr.h>
#include "esphome/core/time_conversion.h"

namespace esphome::roller_guard {
class RollerGuard : public Component, public cover::Cover, public AsyncWebHandler,
                    private ::taron::roller::MotorSink {
 public:
  RollerGuard() : controller_(*this), wizard_(controller_) {}
  void set_pwm_output(output::FloatOutput *v) { pwm_ = v; }
  void set_ain1_output(output::BinaryOutput *v) { ain1_ = v; }
  void set_ain2_output(output::BinaryOutput *v) { ain2_ = v; }
  void set_standby_output(output::BinaryOutput *v) { standby_ = v; }
  void set_motor_max_on_ms(uint32_t v) { record_.max_on_ms = v; }
  void set_device_id(const std::string &v) { device_id_ = v; }
  void set_home_id(const std::string &v) { home_id_ = v; }
  void set_mqtt_host(const std::string &v) { mqtt_host_ = v; }
  void set_mqtt_username(const std::string &v) { mqtt_username_ = v; }
  void set_mqtt_password(const std::string &v) { mqtt_password_ = v; }
  void set_cloud_url(const std::string &v) { cloud_url_ = v; }
  void set_device_token(const std::string &v) { device_token_ = v; }
  void setup() override;
  void loop() override;
  void on_shutdown() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE - 1; }
  cover::CoverTraits get_traits() override;
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;
  void buttons(bool up, bool down);
  void stop_now();
  void link_lost();
  void begin_update();
  void progress_update();
  void update_failed();
  void clock_synced();
  bool confirm_boot_health();

 protected:
  void control(const cover::CoverCall &call) override;
  void write(const ::taron::roller::Outputs &v) override;
  void publish_guard_state_();
  std::string action_(JsonObject root);
  bool persist_(::taron::roller::Record value);
  void apply_record_();
  void abort_service_();
  void tick_buttons_(uint32_t now);
  void manual_action_();
  void update_override_();
  void cloud_override_(JsonObject root);
  void cache_setup_();
  bool cache_persist_(const ::taron::roller::ScheduleCache &value);
  void cache_receive_(JsonObject root);
  void cache_tick_();
  void cache_state_(JsonObject root);
  void network_tick_();
  void network_state_(JsonObject root);
  static void network_event_(void *arg,esp_event_base_t base,int32_t id,void *data);
  bool wifi_observer_{false},ip_observer_{false};
  uint32_t network_diagnostics_at_{0};
  std::atomic<uint32_t> wifi_disconnects_{0},wifi_last_reason_{0},wifi_last_disconnect_at_{0},wifi_got_ip_{0};
  std::string network_diagnostics_;
  static void IRAM_ATTR output_guard_isr_(void *arg);
  static void ota_recovery_task_(void *arg);
  static __attribute__((always_inline)) inline uint32_t output_now_ms_() {
    return esphome::micros_to_millis(static_cast<uint64_t>(esp_timer_get_time()));
  }
  void observe_output_guard_(uint32_t now);
  static std::string uuid_();
  void mqtt_setup_();
  void mqtt_publish_(const std::string &suffix, const std::string &payload, int qos=1, bool retain=false);
  static void mqtt_event_(void *arg, esp_event_base_t base, int32_t id, void *data);
  void mqtt_message_(const std::string &payload, bool lease = false, bool config = false, bool updating = false);
  void mqtt_state_();
  void mqtt_tick_(uint32_t now);
  void mqtt_ack_(int index, const char *status, const char *result);
  void event_(const char *type, const char *detail);
  bool clock_valid_() const;
  void cloud_setup_();
  void cloud_tick_();
  void cloud_message_(const std::string &body, bool updating = false);
  static void cloud_event_(void *arg, esp_event_base_t base, int32_t id, void *data);
  static void cloud_sender_(void *arg);
  ::taron::roller::Controller controller_;
  ::taron::roller::Commissioning wizard_;
  ::taron::roller::Record record_{};
  ::taron::roller::ScheduleCache schedule_cache_{};
  std::array<ESPPreferenceObject,2> cache_preferences_{};
  unsigned cache_bank_{0};
  bool cache_motion_{false};
  uint32_t cache_deferred_consume_s_{0};
  std::string cache_last_id_,cache_last_result_;
  ::taron::roller::BootHealthGate boot_health_;
  ::taron::roller::ProvisioningWindow provisioning_;
  ::taron::roller::UpdateFence update_fence_;
  ::taron::roller::OtaRecovery ota_recovery_;
  ::taron::roller::ReleaseLatch button_release_;
  ::taron::roller::OutputWatchdog output_guard_;
  esp_timer_handle_t output_timer_{nullptr};
  portMUX_TYPE output_mux_=portMUX_INITIALIZER_UNLOCKED;
  std::atomic<uint32_t> output_guard_max_gap_ms_{0},output_guard_max_work_us_{0},output_guard_samples_{0},output_guard_last_sample_ms_{0};
  uint32_t output_guard_previous_ms_{0};
  bool output_fault_consumed_{false},output_guard_started_{false};
  bool storage_verified_{false}, boot_confirmed_{false}, ap_requested_{false};
  output::FloatOutput *pwm_{nullptr};
  output::BinaryOutput *ain1_{nullptr}, *ain2_{nullptr}, *standby_{nullptr};
  ESPPreferenceObject preferences_[2];
  unsigned bank_{0};
  ::taron::roller::Outputs last_outputs_{};
  uint32_t last_publish_{0}, last_tick_{0}, last_generation_{0}, state_seq_{0};
  uint32_t last_loop_observed_{0},guard_loop_max_gap_ms_{0};
  uint32_t guard_loop_max_gap_at_ms_{0},guard_loop_max_work_ms_{0};
  const char *guard_loop_slowest_work_{"none"};
  bool loop_seen_{false},startup_network_reported_{false};
  uint32_t both_at_{0}, presence_at_{0}, physical_renew_{0}, physical_seq_{0};
  uint32_t clock_sync_at_{0}, last_telemetry_{0};
  int64_t clock_utc_{0};
  uint32_t mqtt_state_at_{0};
  uint32_t last_reported_revision_{UINT32_MAX};
  std::string mqtt_signature_;
  std::string firmware_elf_sha256_;
  bool presence_{false}, both_held_{false}, up_{false}, down_{false}, old_up_{false}, old_down_{false};
  bool physical_motion_{false}, clock_synced_{false}, mqtt_was_connected_{false};
  ::taron::roller::ManualOverride manual_override_;
  std::string home_id_{"home-main"}, device_id_, boot_id_, csrf_, calibration_id_, lease_id_, snapshot_;
  struct Request { std::string id, body; unsigned transport{0}; uint32_t connection{0}; bool updating{false}; };
  struct Response { std::string id, error; };
  std::deque<Request> requests_;
  std::deque<Response> responses_;
  std::mutex mutex_;
  std::atomic<bool> emergency_stop_{false};
  struct Receipt {
    std::string id, ack;
    std::array<uint8_t,32> hash{};
    uint32_t at{0}, ack_seq{0};
    bool active{false};
  };
  std::array<Receipt,128> receipts_{};
  int active_receipt_{-1};
  bool active_started_{false};
  esp_mqtt_client_handle_t mqtt_client_{nullptr};
  std::atomic<bool> mqtt_connected_{false}, mqtt_lost_{false};
  std::string mqtt_host_, mqtt_username_, mqtt_password_, mqtt_root_, mqtt_will_, mqtt_buffer_, mqtt_in_topic_;
  bool mqtt_retained_{false};
  esp_websocket_client_handle_t cloud_client_{nullptr};
  std::string cloud_url_,device_token_,cloud_headers_,cloud_buffer_;
  std::atomic<bool> cloud_welcome_{false},cloud_hello_{false},cloud_receipt_{false},cloud_close_requested_{false};
  std::atomic<uint32_t> cloud_epoch_{0};
  std::atomic<uint32_t> cloud_generation_{0};
  std::atomic<bool> cloud_can_start_{true},cloud_start_requested_{false};
  std::atomic<uint32_t> cloud_retry_at_{0},cloud_backoff_{1000},cloud_connected_at_{0};
  struct Fact { std::string id,suffix,body; };
  std::deque<Fact> cloud_out_;
  std::string cloud_confirmed_id_;
  ::taron::roller::Mode last_mode_{::taron::roller::Mode::IDLE};
};
}  // namespace esphome::roller_guard
