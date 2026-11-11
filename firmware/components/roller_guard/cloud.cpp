#include "roller_guard.h"
#include "esphome/core/hal.h"
#include <esp_crt_bundle.h>
#include <esp_random.h>
#include <freertos/task.h>
#include "esphome/components/wifi/wifi_component.h"
#include <sys/time.h>

namespace esphome::roller_guard {
void RollerGuard::cloud_setup_() {
  // Fail closed if a deployment accidentally supplies a cleartext endpoint.
  if(cloud_url_.rfind("wss://",0)!=0||device_token_.size()<24)return;
  cloud_headers_="Authorization: Bearer "+device_token_+"\r\nX-TarON-Home: "+home_id_+"\r\nX-TarON-Device: "+device_id_+"\r\n";
  esp_websocket_client_config_t c{};c.uri=cloud_url_.c_str();c.headers=cloud_headers_.c_str();
  c.subprotocol="taron.device.v1";c.crt_bundle_attach=esp_crt_bundle_attach;
  c.skip_cert_common_name_check=false;c.buffer_size=4608;c.task_stack=5120;c.task_prio=1;
  c.network_timeout_ms=5000;c.reconnect_timeout_ms=1000+esp_random()%1000;
  c.ping_interval_sec=15;c.pingpong_timeout_sec=15;
  // Keep the SDK transport task alive across DNS, TLS, Wi-Fi and poll failures.
  // The previous manual FINISH/start lifecycle could leave cloud_can_start_
  // false indefinitely if a failure did not complete that lifecycle cleanly.
  c.disable_auto_reconnect=false;c.enable_close_reconnect=true;
  cloud_client_=esp_websocket_client_init(&c);
  if(!cloud_client_)return;
  esp_websocket_register_events(cloud_client_,WEBSOCKET_EVENT_ANY,&RollerGuard::cloud_event_,this);
  xTaskCreate(&RollerGuard::cloud_sender_,"taron-cloud-tx",5120,this,1,nullptr);
}
void RollerGuard::cloud_event_(void *arg,esp_event_base_t,int32_t id,void *data) {
  auto *self=static_cast<RollerGuard*>(arg); auto *event=static_cast<esp_websocket_event_data_t*>(data);
  if(id==WEBSOCKET_EVENT_CONNECTED) {++self->cloud_generation_;self->cloud_welcome_=false;self->cloud_hello_=true;self->cloud_close_requested_=false;self->cloud_connected_at_=millis();}
  if(id==WEBSOCKET_EVENT_DISCONNECTED||id==WEBSOCKET_EVENT_CLOSED) {
    const uint32_t backoff=self->cloud_backoff_.load();
    const uint32_t retry=backoff+esp_random()%(backoff/4+1);
    esp_websocket_client_set_reconnect_timeout(self->cloud_client_,static_cast<int>(retry));
    self->cloud_backoff_=std::min<uint32_t>(backoff*2,24000u);
  }
  if(id==WEBSOCKET_EVENT_FINISH) {
    const uint32_t backoff=self->cloud_backoff_;self->cloud_retry_at_=millis()+backoff+esp_random()%(backoff/4+1);
    self->cloud_backoff_=std::min<uint32_t>(backoff*2,24000u);self->cloud_can_start_=true;
  }
  if(id==WEBSOCKET_EVENT_DISCONNECTED||id==WEBSOCKET_EVENT_CLOSED) {++self->cloud_generation_;self->cloud_welcome_=false;self->mqtt_connected_=false;self->mqtt_lost_=true;}
  if(id!=WEBSOCKET_EVENT_DATA||event->op_code!=1||event->payload_len<=0||event->payload_len>4608)return;
  if(event->payload_offset==0) self->cloud_buffer_.clear();
  if(static_cast<size_t>(event->payload_offset)!=self->cloud_buffer_.size()) {self->cloud_buffer_.clear();return;}
  self->cloud_buffer_.append(event->data_ptr,event->data_len);
  if(self->cloud_buffer_.size()!=static_cast<size_t>(event->payload_len))return;
  bool stop=false,actuation=false;json::parse_json(self->cloud_buffer_,[&](JsonObject r){stop=r["type"]=="command"&&r["payload"]["type"]=="stop";actuation=r["type"]=="command"||r["type"]=="config"||r["type"]=="lease";return true;});
  std::lock_guard<std::mutex> lock(self->mutex_);
  if(stop) {if(self->requests_.size()>=16)self->requests_.pop_back();self->requests_.push_front({"",self->cloud_buffer_,4,self->cloud_generation_.load()});}
  else if(self->requests_.size()<16)self->requests_.push_back({"",self->cloud_buffer_,4,self->cloud_generation_.load(),actuation&&!self->update_fence_.allows()});
}
void RollerGuard::cloud_sender_(void *arg) {
  auto *self=static_cast<RollerGuard*>(arg);uint32_t last=0,first=0;std::string last_id;
  for(;;) {
    // Creating the transport/CA bundle can take seconds on the C3. Keep all
    // SDK lifecycle work off the main loop that enforces motor deadlines.
    if(self->cloud_start_requested_.exchange(false)) {
      if(esp_websocket_client_start(self->cloud_client_)!=ESP_OK) {
        self->cloud_retry_at_=millis()+1000;self->cloud_can_start_=true;
      }
    }
    if(esp_websocket_client_is_connected(self->cloud_client_)) {
      if(self->cloud_hello_.exchange(false)) {
        auto hello=json::build_json([&](JsonObject r){r["schema_version"]=1;r["type"]="hello";r["home_id"]=self->home_id_;r["device_id"]=self->device_id_;r["boot_id"]=self->boot_id_;});
        if(esp_websocket_client_send_text(self->cloud_client_,hello.c_str(),hello.size(),pdMS_TO_TICKS(1000))<0)self->cloud_hello_=true;
        last_id.clear();last=0;
      }
      if(self->cloud_welcome_) {
        Fact fact;{std::lock_guard<std::mutex> lock(self->mutex_);if(!self->cloud_out_.empty())fact=self->cloud_out_.front();}
        if(!fact.id.empty()&&fact.id!=last_id)first=millis();
        if(!fact.id.empty()&&(fact.id!=last_id||millis()-last>=2000)) {
          auto prefix=json::build_json([&](JsonObject r){r["schema_version"]=1;r["type"]="device_message";r["epoch"]=self->cloud_epoch_.load();r["frame_id"]=fact.id;r["device_id"]=self->device_id_;r["suffix"]=fact.suffix;});
          std::string body(prefix.c_str(),prefix.size()-1);body+=",\"payload\":"+fact.body+"}";
          esp_websocket_client_send_text(self->cloud_client_,body.c_str(),body.size(),pdMS_TO_TICKS(1000));
          last=millis();last_id=fact.id;
        }
        if(!fact.id.empty()&&millis()-first>=15000) {
          self->cloud_welcome_=false;self->mqtt_connected_=false;self->mqtt_lost_=true;
          if(!self->cloud_close_requested_.exchange(true))esp_websocket_client_close(self->cloud_client_,pdMS_TO_TICKS(1000));
        }
      } else if(millis()-self->cloud_connected_at_>=10000&&!self->cloud_close_requested_.exchange(true)) {
        esp_websocket_client_close(self->cloud_client_,pdMS_TO_TICKS(1000));
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
void RollerGuard::cloud_tick_() {
  if(cloud_client_&&!esp_websocket_client_is_connected(cloud_client_))cloud_welcome_=false;
  if(cloud_client_&&cloud_can_start_&&static_cast<int32_t>(millis()-cloud_retry_at_.load())>=0&&clock_valid_()&&wifi::global_wifi_component->is_connected()) {
    cloud_can_start_=false;
    cloud_start_requested_=true;
  }
}
void RollerGuard::cloud_message_(const std::string &body,bool updating) {
  json::parse_json(body,[&](JsonObject r) {
    if(r["schema_version"]!=1)return false;
    const std::string type=r["type"]|"";
    if(type=="welcome") {
      if(!r["epoch"].is<uint32_t>()||r["epoch"].as<uint32_t>()==0)return false;
      cloud_epoch_=r["epoch"].as<uint32_t>();cloud_welcome_=true;mqtt_connected_=true;cloud_backoff_=1000;
      mqtt_signature_.clear();publish_guard_state_();
      return true;
    }
    if(!cloud_welcome_||r["epoch"].as<uint32_t>()!=cloud_epoch_)return false;
    if(type=="schedule_cache") {cache_receive_(r["payload"].as<JsonObject>());return true;}
    if(type=="override") {cloud_override_(r["payload"].as<JsonObject>());return true;}
    if(type=="receipt") {
      const std::string id=r["frame_id"]|"";std::lock_guard<std::mutex> lock(mutex_);
      if(!cloud_out_.empty()&&cloud_out_.front().id==id)cloud_out_.pop_front();
      return true;
    }
    if(type=="resume") {
      const JsonArray ids=r["command_ids"].as<JsonArray>();
      for(JsonVariant id:ids)for(const auto &e:receipts_)if(e.id==id.as<std::string>()&&!e.ack.empty())mqtt_publish_("ack",e.ack);
      return true;
    }
    if(type=="command"||type=="lease"||type=="config") {
      std::string payload;serializeJson(r["payload"],payload);if(payload.size()>4096)return false;
      mqtt_message_(payload,type=="lease",type=="config",updating);return true;
    }
    return false;
  });
}
void RollerGuard::cloud_override_(JsonObject root) {
  if(root["schema_version"]!=1||root["target_boot_id"].as<std::string>()!=boot_id_||!root["observed_manual_event_id"].is<const char*>()||!clock_valid_())return;
  if(!root["issued_at_ms"].is<int64_t>()||!root["expires_at_ms"].is<int64_t>()||!root["until_epoch_s"].is<uint32_t>())return;
  timeval tv{};gettimeofday(&tv,nullptr);const int64_t now=static_cast<int64_t>(tv.tv_sec)*1000+tv.tv_usec/1000;
  const auto issued=root["issued_at_ms"].as<int64_t>(),expires=root["expires_at_ms"].as<int64_t>();
  const auto until=root["until_epoch_s"].as<uint32_t>();
  if(issued>now+2000||expires<=now||expires<=issued||expires-issued>30000||static_cast<int64_t>(until)>tv.tv_sec+86400)return;
  if(manual_override_.synchronize(root["observed_manual_event_id"].as<std::string>(),until,tv.tv_sec,millis()))publish_guard_state_();
}
}  // namespace esphome::roller_guard
