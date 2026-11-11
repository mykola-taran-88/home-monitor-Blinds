#include "roller_guard.h"
#include "ui.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"
#include <esp_random.h>
#include <ctime>
#include <cstdio>
#include <sys/time.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <esp_task_wdt.h>
#include <freertos/task.h>
#include "esphome/components/wifi/wifi_component.h"

namespace esphome::roller_guard {
using namespace ::taron::roller;
static const char *const TAG = "roller_guard";
static void send_json(AsyncWebServerRequest *request,const char *status,const std::string &body) {
  // ESPHome 2026.10.2 maps several valid codes (including 202/403) to 500.
  // Set the native HTTP status after constructing the managed response.
  auto *response=request->beginResponse(200,"application/json",body);
  httpd_resp_set_status(*request,status);
  response->addHeader("Cache-Control","no-store");response->addHeader("Connection","close");request->send(response);
}
const char *mode_name(Mode v) {
  switch(v) {
    case Mode::IDLE:return "idle"; case Mode::STARTING:return "starting";
    case Mode::OPENING:return "opening"; case Mode::CLOSING:return "closing";
    case Mode::JOGGING:return "jogging"; case Mode::CALIBRATING:return "calibrating";
    case Mode::FAULT:return "fault"; case Mode::UPDATING:return "updating";
  } return "unknown";
}
const char *result_name(Result v) {
  switch(v) {
    case Result::OK:return "ok"; case Result::NO_OP:return "no_op";
    case Result::BUSY:return "busy"; case Result::INVALID_VALUE:return "invalid_value";
    case Result::CALIBRATION_REQUIRED:return "calibration_required";
    case Result::POSITION_UNKNOWN:return "position_unknown";
    case Result::SERVICE_REQUIRED:return "service_required";
    case Result::SERVICE_LEASE_EXPIRED:return "service_lease_expired";
    case Result::MOTION_TIMEOUT:return "motion_timeout"; case Result::USER_STOP:return "user_stop";
    case Result::LINK_LOSS:return "link_loss"; case Result::TARGET_ESTIMATE_REACHED:return "target_estimate_reached";
    case Result::CONFIG_CHANGED:return "config_changed"; case Result::FAULT_ACTIVE:return "fault_active";
    case Result::UPDATING:return "updating";
    case Result::CONTROL_LOOP_STALL:return "control_loop_stall";
  } return "unknown";
}
const char *stage_name(Stage v) {
  switch(v) {
    case Stage::NONE:return "none"; case Stage::REFERENCE:return "reference";
    case Stage::OPEN_READY:return "open_ready"; case Stage::OPEN_MOVING:return "open_moving";
    case Stage::CLOSE_READY:return "close_ready"; case Stage::CLOSE_MOVING:return "close_moving";
    case Stage::VERIFY:return "verify"; case Stage::SAVED:return "saved"; case Stage::ABORTED:return "aborted";
  } return "unknown";
}
std::string RollerGuard::uuid_() {
  uint8_t b[16]; esp_fill_random(b,sizeof(b)); b[6]=(b[6]&15)|64; b[8]=(b[8]&63)|128;
  char s[37]; snprintf(s,sizeof(s),"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
    b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15]); return s;
}
bool RollerGuard::clock_valid_() const {
  if(!clock_synced_ || millis()-clock_sync_at_>=86400000u) return false;
  const int64_t expected=clock_utc_+(millis()-clock_sync_at_)/1000;
  return std::llabs(static_cast<int64_t>(std::time(nullptr))-expected)<=2 && expected>1735689600;
}
void RollerGuard::clock_synced() {
  clock_sync_at_=millis();clock_utc_=std::time(nullptr);clock_synced_=true;
}
void RollerGuard::setup() {
  ESP_LOGW(TAG,"Starting guarded controller");
  controller_.boot(millis()); boot_id_=uuid_(); csrf_=uuid_();
  // The 5 ms motor-control loop must preempt TLS workers (priority 1).
  vTaskPrioritySet(nullptr,4);
  // The SDK string getter is shortened by CONFIG_APP_RETRIEVE_LEN_ELF_SHA.
  // Provisioning and OTA must compare the complete ELF identity.
  const auto *app=esp_app_get_description();
  static constexpr char hex[]="0123456789abcdef";
  firmware_elf_sha256_.reserve(64);
  for(const uint8_t byte:app->app_elf_sha256) {
    firmware_elf_sha256_+=hex[byte>>4];firmware_elf_sha256_+=hex[byte&15];
  }
  Record a{},b{};
  preferences_[0]=global_preferences->make_preference<Record>(0x54415232u,true);
  preferences_[1]=global_preferences->make_preference<Record>(0x54415233u,true);
  const bool av=preferences_[0].load(&a)&&record_valid(a), bv=preferences_[1].load(&b)&&record_valid(b);
  if (av || bv) { bank_=bv && (!av || b.revision>a.revision) ? 1 : 0; record_=bank_ ? b : a; }
  storage_verified_=av||bv;
  if(!storage_verified_ && !persist_(record_)) {controller_.begin_update(millis());mark_failed();return;}
  apply_record_(); cache_setup_(); this->position=NAN;
  esp_timer_create_args_t output_timer_args{};output_timer_args.callback=&RollerGuard::output_guard_isr_;
  output_timer_args.arg=this;output_timer_args.dispatch_method=ESP_TIMER_ISR;output_timer_args.name="taron-output";
  output_timer_args.skip_unhandled_events=true;output_guard_previous_ms_=output_now_ms_();
  if(esp_timer_create(&output_timer_args,&output_timer_)!=ESP_OK || esp_timer_start_periodic(output_timer_,5000)!=ESP_OK) {
    if(output_timer_){esp_timer_delete(output_timer_);output_timer_=nullptr;}
    controller_.begin_update(millis());mark_failed();return;
  }
  output_guard_started_=true;
  if(xTaskCreate(&RollerGuard::ota_recovery_task_,"taron-ota-recover",4096,this,2,nullptr)!=pdPASS) {
    controller_.begin_update(millis());mark_failed();return;
  }
  ESP_LOGW(TAG,"Output ISR and OTA recovery ready");
  web_server_base::global_web_server_base->add_handler(this);
  // Register the guard before stock cover handlers, but let WebServer start
  // its listener after WiFi has initialized lwIP. Binding here (HARDWARE)
  // takes an uninitialized lwIP mutex and aborts on a real ESP32-C3.
  mqtt_setup_(); publish_guard_state_();
  ESP_LOGW(TAG,"Guard setup complete");
}
void RollerGuard::apply_record_() {
  Config c; c.max_on_ms=record_.max_on_ms; c.dead_time_ms=record_.dead_time_ms;
  c.jog_step_ms=record_.jog_step_ms; c.reverse_motor=record_.reverse_motor;
  c.stop_on_link_loss=record_.stop_on_link_loss; controller_.configure(c);
  if (record_.open_ms && record_.close_ms) controller_.install_calibration({record_.open_ms,record_.close_ms,record_.revision});
  else controller_.restore_calibration({});
}
bool RollerGuard::persist_(Record value) {
  if (controller_.moving() || controller_.updating() || record_.revision==UINT32_MAX) return false;
  value.revision=record_.revision+1; value.checksum=record_crc(value);
  if (!record_valid(value)) return false;
  const auto next=1-bank_; Record readback{};
  if (!preferences_[next].save(&value) || !global_preferences->sync() ||
      !preferences_[next].load(&readback) || !record_valid(readback) ||
      readback.checksum!=value.checksum || readback.revision!=value.revision) return false;
  record_=value; bank_=next; storage_verified_=true; return true;
}
void RollerGuard::abort_service_() {
  if (wizard_.active()) wizard_.abort(millis());
  calibration_id_.clear(); lease_id_.clear(); physical_motion_=false;
}
void RollerGuard::loop() {
  const auto now=millis();
  if(!startup_network_reported_ && now>=5000) {
    startup_network_reported_=true;
    wifi_mode_t radio_mode=WIFI_MODE_NULL;int8_t tx_power=0;
    const auto mode_result=esp_wifi_get_mode(&radio_mode),power_result=esp_wifi_get_max_tx_power(&tx_power);
    ESP_LOGW(TAG,"Startup network: AP=%u STA-configured=%u connected=%u heap=%u radio=%u/%d tx-quarter-dBm=%d/%d",
      wifi::global_wifi_component->is_ap_active(),wifi::global_wifi_component->has_sta(),
      wifi::global_wifi_component->is_connected(),static_cast<unsigned>(esp_get_free_heap_size()),
      static_cast<unsigned>(radio_mode),mode_result,tx_power,power_result);
  }
  if(loop_seen_ && now-last_loop_observed_>guard_loop_max_gap_ms_) {
    guard_loop_max_gap_ms_=now-last_loop_observed_;guard_loop_max_gap_at_ms_=now;
  }
  last_loop_observed_=now;loop_seen_=true;
  observe_output_guard_(now);
  uint32_t phase_at=now;
  const auto timed=[this,&phase_at](const char *phase) {
    const auto finished=millis(),elapsed=finished-phase_at;phase_at=finished;
    if(elapsed>guard_loop_max_work_ms_){guard_loop_max_work_ms_=elapsed;guard_loop_slowest_work_=phase;}
  };
  if(provisioning_.observe(now,wifi::global_wifi_component->is_ap_active())) {
    abort_service_();controller_.stop(now);wifi::global_wifi_component->disable();event_("provisioning_expired","600_seconds");
  }
  if(provisioning_.active() && controller_.moving()){abort_service_();controller_.stop(now);}
  timed("provisioning");
  const auto output_sample=output_guard_last_sample_ms_.load();
  const bool output_guard_alive=output_guard_started_ && output_guard_samples_>0 && output_now_ms_()-output_sample<=20;
  boot_health_.observe(now,storage_verified_ && record_valid(record_) && output_guard_alive && !controller_.moving() && !controller_.updating() && !wizard_.active() && controller_.fault()==Result::OK && !provisioning_.active());
  timed("boot_health");
  update_override_();
  timed("override_clock");
  if (emergency_stop_.exchange(false)) { abort_service_(); controller_.stop(now); }
  if (now-last_tick_>=10) { last_tick_=now; controller_.tick(now); wizard_.tick(now); tick_buttons_(now); }
  timed("guard_and_buttons");
  Request request;
  { std::lock_guard<std::mutex> lock(mutex_); if (!requests_.empty()) { request=std::move(requests_.front()); requests_.pop_front(); } }
  if (!request.body.empty()) {
    if(request.transport==4) {if(request.connection==cloud_generation_.load())cloud_message_(request.body,request.updating);}
    else if (request.transport) mqtt_message_(request.body,request.transport==2,request.transport==3,request.updating);
    else {
      std::string error="invalid_json";
      json::parse_json(request.body,[&](JsonObject root) { error=request.updating&&root["type"]!="stop"?"updating":action_(root); return true; });
      responses_.push_back({request.id,error}); if(responses_.size()>8) responses_.pop_front();
    }
  }
  timed("input_dispatch");
  mqtt_tick_(now);
  cloud_tick_();
  timed("transport_poll");
  network_tick_();
  cache_tick_();
  timed("cached_schedule");
  if (controller_.mode()!=last_mode_ || controller_.generation()!=last_generation_ || now-last_publish_>=record_.publish_interval_ms)
    publish_guard_state_();
  timed("state_publish");
}
void RollerGuard::on_shutdown() { controller_.stop(millis()); }
void RollerGuard::write(const Outputs &v) {
  const bool changed=v.ain1!=last_outputs_.ain1||v.ain2!=last_outputs_.ain2;
  portENTER_CRITICAL(&output_mux_);
  if(!v.standby||changed||output_guard_.fault()!=OutputWatchdog::Fault::NONE)standby_->turn_off();
  if(!v.standby)output_guard_.drive(false,output_now_ms_(),record_.max_on_ms);
  portEXIT_CRITICAL(&output_mux_);
  if(!v.standby) {pwm_->set_level(0);ain1_->turn_off();ain2_->turn_off();last_outputs_={};return;}
  if(changed)pwm_->set_level(0);
  if(v.ain1)ain1_->turn_on();else ain1_->turn_off();
  if(v.ain2)ain2_->turn_on();else ain2_->turn_off();
  pwm_->set_level(v.pwm);
  // Only the GPIO write is inside the short critical section. PWM/JSON/NVS
  // never run there. A watchdog trip and the final STBY enable are serialized.
  portENTER_CRITICAL(&output_mux_);
  const bool enabled=output_guard_.drive(true,output_now_ms_(),record_.max_on_ms);
  if(enabled)standby_->turn_on();else standby_->turn_off();
  portEXIT_CRITICAL(&output_mux_);
  if(enabled)last_outputs_=v;
  else {pwm_->set_level(0);ain1_->turn_off();ain2_->turn_off();last_outputs_={};}
}
cover::CoverTraits RollerGuard::get_traits() {
  cover::CoverTraits t; t.set_is_assumed_state(true); t.set_supports_stop(true); t.set_supports_position(true); return t;
}
void RollerGuard::control(const cover::CoverCall &call) {
  const bool stop=call.get_stop(); const auto target=call.get_position();
  if (stop) { emergency_stop_=true; defer([this](){manual_action_();}); return; }
  if(!update_fence_.allows())return;
  const auto generation=update_fence_.generation();
  if(target.has_value()) defer([this,target,generation]() {
    if (update_fence_.current(generation) && !wizard_.active() && !provisioning_.active()) {const auto result=controller_.move_to(*target*100,millis());if(result==Result::OK||result==Result::NO_OP)manual_action_();}
  });
}
void RollerGuard::stop_now() { emergency_stop_=true; }
void RollerGuard::link_lost() { defer([this]() { if(!cache_motion_)controller_.link_lost(millis()); }); }
void RollerGuard::begin_update() {
  update_fence_.begin();
  ota_recovery_.begin(output_now_ms_());
  button_release_.require_release();
  abort_service_();controller_.begin_update(millis());
  {std::lock_guard<std::mutex> lock(mutex_);for(auto &request:requests_)request.updating=true;}
  publish_guard_state_();event_("updating","ota_begin");
  // The stock IDF OTA backend marks the running app valid immediately after
  // this authenticated callback. Never let it bypass our 60-second gate.
  if(!boot_confirmed_)esp_restart();
}
void RollerGuard::progress_update() {ota_recovery_.progress(output_now_ms_());}
void RollerGuard::ota_recovery_task_(void *arg) {
  auto *self=static_cast<RollerGuard*>(arg);
  // A stuck SDK shutdown handler must not strand an authenticated failed OTA.
  // This task has its own subscription; feeding App.loop cannot mask its stall.
  ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));
  for(;;) {
    ESP_ERROR_CHECK(esp_task_wdt_reset());
    if(self->ota_recovery_.restart_due(output_now_ms_()))esp_restart();
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
void RollerGuard::update_failed() {
  // Auth/handshake errors before OTA_STARTED must not affect the motor or boot.
  if(update_fence_.allows())return;
  // Arm first: state publication, socket cleanup, or SDK timers must not be
  // prerequisites for recovery. esp_restart runs on our own task because the
  // Wi-Fi shutdown handler can itself depend on the SDK timer task.
  ota_recovery_.failed(output_now_ms_());
  presence_=false;button_release_.require_release();abort_service_();controller_.begin_update(millis());
  {std::lock_guard<std::mutex> lock(mutex_);for(auto &request:requests_)request.updating=true;}
  publish_guard_state_();event_("ota_failed","upload_failed_safe_restart");
}
void RollerGuard::buttons(bool up,bool down) { up_=up; down_=down; if(up&&down) emergency_stop_=true; }
void RollerGuard::manual_action_() {
  cache_motion_=false;
  manual_override_.manual(uuid_(),record_.manual_override_minutes,millis(),clock_valid_()?std::time(nullptr):0);
}
void RollerGuard::update_override_() {
  manual_override_.tick(millis(),clock_valid_()?std::time(nullptr):0);
}
bool RollerGuard::confirm_boot_health() {
  if(boot_confirmed_ || !boot_health_.ready(millis()))return false;
  esp_ota_img_states_t state{};
  const auto status=esp_ota_get_state_partition(esp_ota_get_running_partition(),&state);
  if(status==ESP_OK && state==ESP_OTA_IMG_PENDING_VERIFY) {
    if(esp_ota_mark_app_valid_cancel_rollback()!=ESP_OK)return false;
  } else if(status!=ESP_ERR_NOT_FOUND && (status!=ESP_OK || (state!=ESP_OTA_IMG_VALID && state!=ESP_OTA_IMG_UNDEFINED)))return false;
  boot_confirmed_=true;event_("boot_healthy","storage_and_guard_loop_60s");return true;
}
void RollerGuard::tick_buttons_(uint32_t now) {
  if(!button_release_.allows(up_,down_)){old_up_=up_;old_down_=down_;return;}
  if (up_&&down_) {
    if (!both_held_) { both_at_=now; both_held_=true; manual_action_(); abort_service_(); controller_.stop(now); }
    if(now-both_at_>=3000) { presence_=true; presence_at_=now; }
    if(now-both_at_>=8000 && !ap_requested_ && !wifi::global_wifi_component->is_connected()) {ap_requested_=true;wifi::global_wifi_component->enable();wifi::global_wifi_component->set_ap_timeout(1);}
    old_up_=up_; old_down_=down_; return;
  }
  if (both_held_) { both_held_=false; old_up_=up_; old_down_=down_; return; }
  if(presence_&&now-presence_at_>=60000) presence_=false;
  const bool press=(up_&&!old_up_)||(down_&&!old_down_);
  if (physical_motion_ && !up_&&!down_) {
    if(wizard_.stage()==Stage::OPEN_MOVING || wizard_.stage()==Stage::CLOSE_MOVING) wizard_.finish_measure(now);
    else controller_.stop(now);
    physical_motion_=false;
  }
  ap_requested_=false;
  if(press && !controller_.updating() && !provisioning_.active()) {
    const bool up=up_ != static_cast<bool>(record_.swap_buttons);
    if(controller_.moving()) { manual_action_(); controller_.stop(now); if(wizard_.active()) abort_service_(); }
    else if(wizard_.active()) {
      physical_motion_=wizard_.stage()==Stage::OPEN_READY||wizard_.stage()==Stage::CLOSE_READY ? wizard_.measure(up,now) : wizard_.jog(up,now);
      physical_seq_+=1; physical_renew_=now;
    } else {
      const auto r=controller_.move_to(up?100:0,now);
      if(r==Result::OK) { manual_action_(); event_("manual_button",up?"open":"close"); }
    }
  }
  if(physical_motion_ && controller_.moving() && now-physical_renew_>=200) {
    physical_renew_=now; wizard_.renew(++physical_seq_,now);
  }
  old_up_=up_; old_down_=down_;
}
void RollerGuard::publish_guard_state_() {
  const auto now=millis(); last_mode_=controller_.mode(); last_generation_=controller_.generation(); last_publish_=now; ++state_seq_;
  position=controller_.position_known()?controller_.position()/100:NAN;
  current_operation=!controller_.moving()?cover::COVER_OPERATION_IDLE:controller_.upward()?cover::COVER_OPERATION_OPENING:cover::COVER_OPERATION_CLOSING;
  publish_state(false);
  auto body=json::build_json([&](JsonObject root) {
    cache_state_(root);network_state_(root);
    root["schema_version"]=1; root["home_id"]=home_id_; root["device_id"]=device_id_; root["boot_id"]=boot_id_; root["state_seq"]=state_seq_;
    root["state"]=mode_name(controller_.mode()); root["moving"]=controller_.moving(); root["clock_valid"]=clock_valid_();
    if(controller_.position_known()) root["position_pct"]=static_cast<int>(std::round(controller_.position())); else root["position_pct"]=nullptr;
    root["position_quality"]=controller_.position_known()?"estimated":"unknown";
    if(controller_.target_known())root["target_position_pct"]=controller_.target();else root["target_position_pct"]=nullptr;
    root["fault"]=result_name(controller_.fault()); root["last_result"]=result_name(controller_.last_result());
    root["config_revision"]=record_.revision; root["calibration_valid"]=controller_.calibration().valid(record_.max_on_ms);
    root["manual_override_until"]=manual_override_.until(); root["firmware_version"]="1.1.5"; root["uptime_ms"]=now;
    root["boot_healthy"]=boot_confirmed_;root["storage_verified"]=storage_verified_;root["provisioning_active"]=provisioning_.active();
    root["firmware_elf_sha256"]=firmware_elf_sha256_;
    root["guard_loop_max_gap_ms"]=guard_loop_max_gap_ms_;
    root["guard_loop_max_gap_at_ms"]=guard_loop_max_gap_at_ms_;
    root["guard_loop_max_work_ms"]=guard_loop_max_work_ms_;
    root["guard_loop_slowest_work"]=guard_loop_slowest_work_;
    root["output_guard_started"]=output_guard_started_;root["output_guard_samples"]=output_guard_samples_.load();
    root["output_guard_max_gap_ms"]=output_guard_max_gap_ms_.load();root["output_guard_max_work_us"]=output_guard_max_work_us_.load();
    root["output_guard_heartbeat_limit_ms"]=OutputWatchdog::HEARTBEAT_LIMIT_MS;
    root["output_guard_dispatch"]="iram_isr";
    root["manual_event_id"]=manual_override_.event_id();root["manual_override_active"]=manual_override_.active();
    root["manual_override_remaining_s"]=manual_override_.remaining_s(now);
    timeval observed{};gettimeofday(&observed,nullptr);root["observed_at_ms"]=static_cast<int64_t>(observed.tv_sec)*1000+observed.tv_usec/1000;
    root["csrf"]=csrf_; root["physical_presence"]=presence_&&now-presence_at_<60000;
    root["calibration_id"]=calibration_id_; root["service_lease_id"]=lease_id_; root["calibration_stage"]=stage_name(wizard_.stage());
    root["open_samples"]=wizard_.open_count(); root["close_samples"]=wizard_.close_count(); root["verification_confirmed"]=wizard_.verified();
    root["verification_step"]=wizard_.verification_step();root["next_verification_target"]=wizard_.next_verification_target();
    auto config=root["config"].to<JsonObject>();
    config["motor_max_on_ms"]=record_.max_on_ms; config["dead_time_ms"]=record_.dead_time_ms; config["jog_step_ms"]=record_.jog_step_ms;
    config["reverse_motor"]=bool(record_.reverse_motor); config["swap_buttons"]=bool(record_.swap_buttons); config["stop_on_link_loss"]=bool(record_.stop_on_link_loss);
    config["manual_override_minutes"]=record_.manual_override_minutes; config["group_buttons"]=bool(record_.group_buttons); config["publish_interval_ms"]=record_.publish_interval_ms;
    config["open_ms"]=record_.open_ms; config["close_ms"]=record_.close_ms;
    config["manual_override_min"]=record_.manual_override_minutes;config["group_button_events"]=bool(record_.group_buttons);config["state_publish_interval_ms"]=record_.publish_interval_ms;
    config["open_duration_ms"]=record_.open_ms;config["close_duration_ms"]=record_.close_ms;
    auto ops=root["operations"].to<JsonArray>(); for(const auto &op:responses_) { auto o=ops.add<JsonObject>(); o["id"]=op.id; o["error"]=op.error; }
  });
  { std::lock_guard<std::mutex> lock(mutex_); snapshot_.assign(body.c_str(),body.size()); }
  mqtt_state_();
}
std::string RollerGuard::action_(JsonObject root) {
  const auto now=millis(); const std::string type=root["type"]|"";
  if(type=="stop") {
    {std::lock_guard<std::mutex> lock(mutex_);requests_.clear();}
    if((root["source"]|"")!=std::string("schedule"))manual_action_();
    abort_service_(); controller_.stop(now); return "";
  }
  if(controller_.updating()) return "updating";
  if(provisioning_.active() && type!="wifi_config")return "provisioning_active";
  if(type=="open"||type=="close"||type=="set_position") {
    if(wizard_.active()) return "service_active";
    if(type=="set_position"&&(!root["position_pct"].is<int>()||root["position_pct"].as<int>()<0||root["position_pct"].as<int>()>100)) return "invalid_value";
    const auto r=controller_.move_to(type=="open"?100:type=="close"?0:root["position_pct"].as<int>(),now);
    if(r!=Result::OK&&r!=Result::NO_OP) return result_name(r);
    if((root["source"]|"")!=std::string("schedule"))manual_action_();
    return "";
  }
  if(type=="schedule_cache_local") {
    if(!root["enabled"].is<bool>())return "invalid_value";
    if(controller_.moving()||wizard_.active())return "busy";
    ScheduleCache next=schedule_cache_;next.local_enabled=root["enabled"].as<bool>();
    if(!cache_persist_(next))return "cache_storage_error";
    cache_last_result_=next.local_enabled?"locally_enabled":"locally_disabled";publish_guard_state_();return "";
  }
  if(type=="clear_fault") {
    portENTER_CRITICAL(&output_mux_);const bool latched=output_guard_.fault()!=OutputWatchdog::Fault::NONE;portEXIT_CRITICAL(&output_mux_);
    if(latched&&(!presence_||now-presence_at_>=60000))return "physical_presence_required";
    if(controller_.clear_fault()!=Result::OK)return "busy";
    if(latched) {
      portENTER_CRITICAL(&output_mux_);const bool cleared=output_guard_.clear(output_now_ms_());portEXIT_CRITICAL(&output_mux_);
      if(!cleared)return "busy";
      output_fault_consumed_=false;presence_=false;
    }
    return "";
  }
  if(type=="wifi_config") {
    if(controller_.moving()||wizard_.active())return "busy";
    if(wifi::global_wifi_component->has_sta()&&(!presence_||now-presence_at_>=60000))return "physical_presence_required";
    if(!root["ssid"].is<const char*>()||!root["password"].is<const char*>())return "invalid_value";
    const std::string ssid=root["ssid"].as<std::string>(),password=root["password"].as<std::string>();
    if(ssid.empty()||ssid.size()>32||password.size()>63||(!password.empty()&&password.size()<8))return "invalid_value";
    wifi::global_wifi_component->save_wifi_sta(ssid,password);presence_=false;
    // AP-only mode deliberately does not run the stock portal's STA scanner.
    // Reboot after the HTTP response so the saved profile starts normally.
    set_timeout("wifi-saved-reboot",750,[](){App.safe_reboot();});return "";
  }
  if(type=="service_begin") {
    if(!presence_||now-presence_at_>=60000) return "physical_presence_required";
    const uint32_t lease=(esp_random()|1u);
    if(!wizard_.begin(now,lease,root["reference_only"]|false)) return "busy";
    presence_=false; manual_action_(); calibration_id_=uuid_(); lease_id_=uuid_(); return "";
  }
  if(type=="config") {
    if(!root["expected_config_revision"].is<uint32_t>()||root["expected_config_revision"].as<uint32_t>()!=record_.revision) return "config_revision_conflict";
    if(controller_.moving()||wizard_.active()) return "busy";
    Record next=record_; JsonObject cfg=root["config"].as<JsonObject>(); if(cfg.isNull()||cfg.size()==0) return "invalid_value";
    for(JsonPair kv:cfg) {
      const std::string raw=kv.key().c_str(),k(config_key(raw)); auto v=kv.value();
      if(raw!=k && cfg.containsKey(k.c_str()) && cfg[k.c_str()]!=v)return "config_alias_conflict";
      if(k=="reverse_motor"||k=="swap_buttons"||k=="stop_on_link_loss"||k=="group_buttons") {
        if(!v.is<bool>()) return "invalid_value";
        const bool b=v.as<bool>();
        if(k=="reverse_motor") next.reverse_motor=b; else if(k=="swap_buttons") next.swap_buttons=b; else if(k=="stop_on_link_loss") next.stop_on_link_loss=b; else next.group_buttons=b;
      } else {
        if(!v.is<uint32_t>()) return "invalid_value";
        auto n=v.as<uint32_t>();
        if(k=="motor_max_on_ms") next.max_on_ms=n; else if(k=="dead_time_ms") next.dead_time_ms=n;
        else if(k=="jog_step_ms") next.jog_step_ms=n; else if(k=="manual_override_minutes") next.manual_override_minutes=n;
        else if(k=="publish_interval_ms") next.publish_interval_ms=n; else return "unknown_field";
      }
    }
    if(next.reverse_motor!=record_.reverse_motor||next.max_on_ms>record_.max_on_ms) {
      if(!presence_||now-presence_at_>=60000) return "physical_presence_required";
    }
    if(next.reverse_motor!=record_.reverse_motor) { next.open_ms=0; next.close_ms=0; }
    if(!persist_(next)) return "config_or_storage_error";
    apply_record_(); event_("config_changed","local"); return "";
  }
  if(!wizard_.active()||root["calibration_id"].as<std::string>()!=calibration_id_||root["service_lease_id"].as<std::string>()!=lease_id_) return "service_required";
  if(type=="lease") return root["seq"].is<uint32_t>()&&wizard_.renew(root["seq"].as<uint32_t>(),now)?"":"service_lease_expired";
  if(type=="abort") { abort_service_(); return ""; }
  if(type=="jog_start") return wizard_.jog((root["direction"]|"")==std::string("up"),now)?"":"invalid_step";
  if(type=="jog_stop") { controller_.stop(now); return ""; }
  if(type=="mark_closed"||type=="mark_open") return wizard_.mark(type=="mark_open",now)?"":"invalid_step";
  if(type=="measure_open_start"||type=="measure_close_start") return wizard_.measure(type=="measure_open_start",now)?"":"invalid_step";
  if(type=="measure_stop") { const auto r=wizard_.finish_measure(now); return r==WizardResult::OK?"":r==WizardResult::INCONSISTENT_TIMES?"inconsistent_times":"invalid_duration"; }
  if(type=="verify_target") return root["position_pct"].is<unsigned>()&&wizard_.verify_target(root["position_pct"].as<unsigned>(),now)?"":"invalid_step";
  if(type=="verify_confirm") return root["confirmed"].as<bool>()&&wizard_.confirm_verification(now)?"":"verification_required";
  if(type=="commit") {
    if(!wizard_.ready_to_commit()) return "verification_required";
    const auto c=wizard_.candidate(); Record next=record_; next.open_ms=c.open_ms; next.close_ms=c.close_ms;
    if(!persist_(next)) return "storage_error";
    wizard_.committed(now); apply_record_(); calibration_id_.clear(); lease_id_.clear(); event_("calibration_committed","local"); return "";
  }
  return "unknown_action";
}
bool RollerGuard::canHandle(AsyncWebServerRequest *request) const {
  char b[AsyncWebServerRequest::URL_BUF_SIZE]; const auto path=request->url_to(b);
  return path=="/"||path=="/taron"||path=="/taron/state"||path=="/taron/action"||path=="/update"||path=="/wifisave"||path.starts_with("/cover/");
}
void RollerGuard::handleRequest(AsyncWebServerRequest *request) {
  char b[AsyncWebServerRequest::URL_BUF_SIZE]; const auto path=request->url_to(b);
  // captive_portal auto-loads HTTP OTA even with web_server.ota=false.
  // Only authenticated native OTA with our update fence may write an image.
  if(path=="/update") {send_json(request,"403 Forbidden","{\"error\":\"use_guarded_native_ota\"}");return;}
  if(path.starts_with("/cover/")) {send_json(request,"403 Forbidden","{\"error\":\"use_guarded_api\"}");return;}
  if(path=="/wifisave") {send_json(request,"403 Forbidden","{\"error\":\"use_guarded_wifi_config\"}");return;}
  if(request->method()==HTTP_GET&&(path=="/"||path=="/taron")) {
    auto *r=request->beginResponse(200,"text/html; charset=utf-8",LOCAL_UI_GZIP,sizeof(LOCAL_UI_GZIP));
    r->addHeader("Content-Encoding","gzip"); r->addHeader("Connection","close");
    r->addHeader("Cache-Control","no-store"); r->addHeader("X-Frame-Options","DENY"); request->send(r); return;
  }
  if(request->method()==HTTP_GET&&path=="/taron/state") {
    std::string state; { std::lock_guard<std::mutex> lock(mutex_); state=snapshot_; }
    auto *r=request->beginResponse(200,"application/json",state); r->addHeader("Cache-Control","no-store"); r->addHeader("Connection","close"); request->send(r); return;
  }
  if(request->method()!=HTTP_POST||path!="/taron/action") { send_json(request,"405 Method Not Allowed","{\"error\":\"method_not_allowed\"}"); return; }
  const auto origin=request->get_header("Origin"), host=request->get_header("Host"), csrf=request->get_header("X-TarON-CSRF");
  if(!csrf.has_value()||*csrf!=csrf_|| (origin.has_value()&&(!host.has_value()||(*origin!="http://"+*host&&*origin!="https://"+*host)))) {
    send_json(request,"403 Forbidden","{\"error\":\"csrf\"}"); return;
  }
  if(request->contentLength()>12500) { send_json(request,"413 Content Too Large","{\"error\":\"payload_too_large\"}"); return; }
  auto body=request->arg("payload"); if(body.empty()||body.size()>4096) { send_json(request,"413 Content Too Large","{\"error\":\"payload_too_large\"}"); return; }
  bool is_stop=false; json::parse_json(body,[&](JsonObject r){is_stop=(r["type"]|"")==std::string("stop"); return true;});
  const auto id=uuid_(); bool full=false,updating=false;
  { std::lock_guard<std::mutex> lock(mutex_); updating=!update_fence_.allows(is_stop); if(is_stop)requests_.clear(); full=requests_.size()>=8; if(!updating&&!full) requests_.push_back({id,std::move(body),0}); }
  if(updating){send_json(request,"409 Conflict","{\"error\":\"updating\"}");return;}
  if(is_stop) emergency_stop_=true;
  if(full&&!is_stop) { send_json(request,"429 Too Many Requests","{\"error\":\"busy\"}"); return; }
  send_json(request,"202 Accepted","{\"request_id\":\""+id+"\",\"accepted\":true}");
}
}  // namespace esphome::roller_guard
