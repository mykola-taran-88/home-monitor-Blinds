#include "roller_guard.h"
#include "esphome/core/hal.h"
#include <mbedtls/sha256.h>
#include <ctime>
#include <vector>
#include <esp_system.h>
#include <sys/time.h>
#include "esphome/components/wifi/wifi_component.h"

namespace esphome::roller_guard {
using namespace ::taron::roller;
extern const char *mode_name(Mode);
extern const char *result_name(Result);
static bool is_uuid(const std::string &s) {
  if(s.size()!=36) return false;
  for(size_t i=0;i<s.size();i++) {
    if(i==8||i==13||i==18||i==23) { if(s[i]!='-') return false; }
    else if(!isxdigit(static_cast<unsigned char>(s[i]))) return false;
  } return true;
}
static int64_t parse_utc(const std::string &s) {
  if(s.size()<20||s.back()!='Z') return -1;
  tm t{}; int end=0;
  if(sscanf(s.c_str(),"%4d-%2d-%2dT%2d:%2d:%2d%n",&t.tm_year,&t.tm_mon,&t.tm_mday,&t.tm_hour,&t.tm_min,&t.tm_sec,&end)!=6||end!=19) return -1;
  unsigned ms=0;
  if(s.size()!=20) {
    if(s[19]!='.'||s.size()<22||s.size()>24) return -1;
    for(size_t i=20;i<s.size()-1;i++) { if(!isdigit(s[i]))return -1; ms=ms*10+s[i]-'0'; }
    for(size_t n=s.size();n<24;n++) ms*=10;
  }
  const auto leap=[](int y){return y%4==0&&(y%100!=0||y%400==0);};
  if(t.tm_year<2020||t.tm_year>2200||t.tm_mon<1||t.tm_mon>12||t.tm_hour<0||t.tm_hour>23||t.tm_min<0||t.tm_min>59||t.tm_sec<0||t.tm_sec>59)return -1;
  const int months[]={31,28,31,30,31,30,31,31,30,31,30,31};
  if(t.tm_mday<1||t.tm_mday>months[t.tm_mon-1]+(t.tm_mon==2&&leap(t.tm_year)))return -1;
  char check[80];snprintf(check,sizeof(check),"%04d-%02d-%02dT%02d:%02d:%02dZ",t.tm_year,t.tm_mon,t.tm_mday,t.tm_hour,t.tm_min,t.tm_sec);
  if(s.substr(0,19)!=std::string(check,19))return -1;
  int64_t days=0;for(int y=1970;y<t.tm_year;y++)days+=365+leap(y);
  for(int m=1;m<t.tm_mon;m++)days+=months[m-1]+(m==2&&leap(t.tm_year));
  days+=t.tm_mday-1;
  return ((days*24+t.tm_hour)*3600+t.tm_min*60+t.tm_sec)*1000+ms;
}
static std::string canonical(JsonObject root) {
  std::vector<std::string> keys; for(JsonPair pair:root)keys.emplace_back(pair.key().c_str()); std::sort(keys.begin(),keys.end());
  std::string out="{"; bool first=true;
  for(const auto &k:keys) { if(!first)out+=","; first=false; out+='"'+k+'"'+":"; serializeJson(root[k],out); } return out+"}";
}
void RollerGuard::mqtt_setup_() {
  mqtt_root_="taron/v1/"+home_id_+"/blinds/"+device_id_+"/";
  if(!cloud_url_.empty()) {cloud_setup_();return;}
  mqtt_will_="{\"schema_version\":1,\"boot_id\":\""+boot_id_+"\",\"status\":\"offline\"}";
  esp_mqtt_client_config_t c{};
  c.broker.address.hostname=mqtt_host_.c_str(); c.broker.address.port=1883; c.broker.address.transport=MQTT_TRANSPORT_OVER_TCP;
  c.credentials.client_id=device_id_.c_str(); c.credentials.username=mqtt_username_.c_str(); c.credentials.authentication.password=mqtt_password_.c_str();
  c.session.keepalive=15; c.session.disable_clean_session=false;
  const auto will_topic=mqtt_root_+"availability";
  c.session.last_will.topic=will_topic.c_str(); c.session.last_will.msg=mqtt_will_.c_str(); c.session.last_will.msg_len=mqtt_will_.size();
  c.session.last_will.qos=1; c.session.last_will.retain=true;
  c.buffer.size=4608; c.buffer.out_size=4608; c.network.reconnect_timeout_ms=3000; c.network.timeout_ms=5000;
  c.outbox.limit=24576;
  mqtt_client_=esp_mqtt_client_init(&c);
  if(mqtt_client_) { esp_mqtt_client_register_event(mqtt_client_,MQTT_EVENT_ANY,&RollerGuard::mqtt_event_,this); esp_mqtt_client_start(mqtt_client_); }
}
void RollerGuard::mqtt_event_(void *arg,esp_event_base_t,int32_t id,void *data) {
  auto *self=static_cast<RollerGuard*>(arg); auto *event=static_cast<esp_mqtt_event_t*>(data);
  if(id==MQTT_EVENT_CONNECTED) {
    self->mqtt_connected_=true;
    for(const char *suffix:{"command","config/set","service/lease"}) esp_mqtt_client_subscribe(self->mqtt_client_,(self->mqtt_root_+suffix).c_str(),std::string(suffix)=="service/lease"?0:1);
  } else if(id==MQTT_EVENT_DISCONNECTED) { self->mqtt_connected_=false; self->mqtt_lost_=true; }
  else if(id==MQTT_EVENT_DATA) {
    if(event->total_data_len<=0||event->total_data_len>4096) return;
    if(event->current_data_offset==0) { self->mqtt_buffer_.clear(); self->mqtt_in_topic_.assign(event->topic,event->topic_len); self->mqtt_retained_=event->retain; }
    if(static_cast<size_t>(event->current_data_offset)!=self->mqtt_buffer_.size()) { self->mqtt_buffer_.clear(); return; }
    self->mqtt_buffer_.append(event->data,event->data_len);
    if(self->mqtt_buffer_.size()!=static_cast<size_t>(event->total_data_len)) return;
    const unsigned transport=self->mqtt_in_topic_==self->mqtt_root_+"command"?1:self->mqtt_in_topic_==self->mqtt_root_+"service/lease"?2:self->mqtt_in_topic_==self->mqtt_root_+"config/set"?3:0;
    if(!transport||self->mqtt_retained_) return; // Retained actuation is never executed.
    bool stop=false; json::parse_json(self->mqtt_buffer_,[&](JsonObject r) { stop=(r["type"]|"")==std::string("stop"); return true; });
    std::lock_guard<std::mutex> lock(self->mutex_);
    if(stop) { if(self->requests_.size()>=8)self->requests_.pop_back(); self->requests_.push_front({"",self->mqtt_buffer_,transport}); }
    else if(self->requests_.size()<8) self->requests_.push_back({"",self->mqtt_buffer_,transport,0,!self->update_fence_.allows()});
  }
}
void RollerGuard::mqtt_publish_(const std::string &suffix,const std::string &body,int qos,bool retain) {
  if(!cloud_url_.empty()) {
    std::lock_guard<std::mutex> lock(mutex_);
    if(suffix=="state"||suffix=="telemetry"||suffix=="availability"||suffix=="config/reported") {
      // Do not replace the in-flight front record; its receipt identifies it.
      for(auto i=cloud_out_.begin();i!=cloud_out_.end();++i)if(i!=cloud_out_.begin()&&i->suffix==suffix){cloud_out_.erase(i);break;}
    }
    if(cloud_out_.size()<128)cloud_out_.push_back({uuid_(),suffix,body});
    return;
  }
  if(mqtt_client_&&mqtt_connected_) esp_mqtt_client_enqueue(mqtt_client_,(mqtt_root_+suffix).c_str(),body.c_str(),body.size(),qos,retain,true);
}
void RollerGuard::event_(const char *type,const char *detail) {
  auto body=json::build_json([&](JsonObject r) {r["schema_version"]=1;r["home_id"]=home_id_;r["device_id"]=device_id_;r["boot_id"]=boot_id_;r["event_id"]=uuid_();r["type"]=type;r["detail"]=detail;r["group_buttons"]=bool(record_.group_buttons);r["state_seq"]=state_seq_;r["cloud_linked"]=mqtt_connected_.load();timeval tv{};gettimeofday(&tv,nullptr);r["occurred_at_ms"]=clock_valid_()?static_cast<int64_t>(tv.tv_sec)*1000+tv.tv_usec/1000:0;});
  mqtt_publish_("event",std::string(body.c_str(),body.size()));
}
void RollerGuard::mqtt_state_() {
  if(!mqtt_connected_) return;
  // Never export the local CSRF nonce or service capability in a retained state.
  std::string public_state;
  json::parse_json(snapshot_,[&](JsonObject r) {r.remove("csrf");r.remove("service_lease_id");r.remove("operations");r.remove("physical_presence");serializeJson(r,public_state);return true;});
  std::string signature;json::parse_json(public_state,[&](JsonObject r){r.remove("state_seq");r.remove("uptime_ms");r.remove("observed_at_ms");r.remove("manual_override_remaining_s");r.remove("output_guard_samples");serializeJson(r,signature);return true;});
  if(signature!=mqtt_signature_ || millis()-mqtt_state_at_>=30000) {
    mqtt_signature_=signature;mqtt_state_at_=millis();mqtt_publish_("state",public_state,1,true);
  }
  if(last_reported_revision_!=record_.revision) {
    auto reported=json::build_json([&](JsonObject r){r["schema_version"]=1;r["boot_id"]=boot_id_;r["revision"]=record_.revision;json::parse_json(snapshot_,[&](JsonObject s){r["config"].set(s["config"]);return true;});});
    mqtt_publish_("config/reported",std::string(reported.c_str(),reported.size()),1,true);last_reported_revision_=record_.revision;
  }
  if(millis()-last_telemetry_>=60000) {
    last_telemetry_=millis(); auto t=json::build_json([&](JsonObject r){r["schema_version"]=1;r["boot_id"]=boot_id_;r["uptime_ms"]=millis();r["free_heap"]=esp_get_free_heap_size();r["wifi_rssi"]=wifi::global_wifi_component->wifi_rssi();});
    mqtt_publish_("telemetry",std::string(t.c_str(),t.size()),0);
  }
}
void RollerGuard::mqtt_ack_(int index,const char *status,const char *result) {
  auto &entry=receipts_[index];
  auto body=json::build_json([&](JsonObject r) {
    r["schema_version"]=1;r["home_id"]=home_id_;r["device_id"]=device_id_;r["boot_id"]=boot_id_;r["command_id"]=entry.id;
    r["ack_seq"]=++entry.ack_seq;r["state_seq"]=state_seq_;r["status"]=status;r["code"]=result;
    if(controller_.position_known())r["position_pct"]=static_cast<int>(std::round(controller_.position()));else r["position_pct"]=nullptr;
    r["position_quality"]=controller_.position_known()?"estimated":"unknown";
    if(wizard_.active()) {r["calibration_id"]=calibration_id_;r["service_lease_id"]=lease_id_;}
  });
  entry.ack.assign(body.c_str(),body.size()); mqtt_publish_("ack",entry.ack);
  if(std::string(status)!="accepted"&&std::string(status)!="started") entry.active=false;
}
void RollerGuard::mqtt_tick_(uint32_t now) {
  if(mqtt_lost_.exchange(false)&&!cache_motion_) controller_.link_lost(now);
  if(mqtt_connected_&&!mqtt_was_connected_) {
    auto body=json::build_json([&](JsonObject r){r["schema_version"]=1;r["boot_id"]=boot_id_;r["status"]="online";});
    mqtt_publish_("availability",std::string(body.c_str(),body.size()),1,true); mqtt_state_();
    auto cfg=json::build_json([&](JsonObject r){r["schema_version"]=1;r["revision"]=record_.revision;JsonObject state;json::parse_json(snapshot_,[&](JsonObject s){r["config"].set(s["config"]);return true;});});
    mqtt_publish_("config/reported",std::string(cfg.c_str(),cfg.size()),1,true);
  } mqtt_was_connected_=mqtt_connected_;
  if(active_receipt_>=0) {
    if(controller_.moving()&&!active_started_&&controller_.energized()) {mqtt_ack_(active_receipt_,"started","motor_enabled");active_started_=true;}
    if(!controller_.moving()) {
      const auto result=controller_.last_result();
      mqtt_ack_(active_receipt_,result==Result::TARGET_ESTIMATE_REACHED?"completed":result==Result::MOTION_TIMEOUT||result==Result::SERVICE_LEASE_EXPIRED||result==Result::CONTROL_LOOP_STALL?"failed":"stopped",result_name(result));
      active_receipt_=-1;active_started_=false;
    }
  }
}
void RollerGuard::mqtt_message_(const std::string &payload,bool lease,bool config,bool updating) {
  json::parse_json(payload,[&](JsonObject r) {
    if(!r["schema_version"].is<unsigned>()||r["schema_version"].as<unsigned>()!=1)return false;
    if(r["target_boot_id"].as<std::string>()!=boot_id_) {
      const auto command_id=r["command_id"].as<std::string>();
      if(is_uuid(command_id)) {auto out=json::build_json([&](JsonObject o){o["schema_version"]=1;o["command_id"]=command_id;o["boot_id"]=boot_id_;o["ack_seq"]=1;o["status"]="rejected";o["code"]="wrong_boot";});mqtt_publish_("ack",std::string(out.c_str(),out.size()));}
      return false;
    }
    if(lease) {
      if(updating)return false;
      if(r["device_id"].as<std::string>()==device_id_&&r["service_lease_id"].as<std::string>()==lease_id_&&r["valid_for_ms"].is<unsigned>()&&r["valid_for_ms"].as<unsigned>()==750&&r["lease_seq"].is<uint32_t>()) wizard_.renew(r["lease_seq"].as<uint32_t>(),millis());
      return true;
    }
    if(config) {
      const auto request_id=r["request_id"].as<std::string>(); if(!is_uuid(request_id))return false;
      if(!r["expected_revision"].is<uint32_t>())return false;
      const auto revision=r["expected_revision"].as<uint32_t>(); r["expected_config_revision"]=revision;r["type"]="config";
      const auto error=updating?std::string("updating"):action_(r); publish_guard_state_();
      auto out=json::build_json([&](JsonObject o){o["schema_version"]=1;o["request_id"]=request_id;o["revision"]=record_.revision;o["error"]=error;json::parse_json(snapshot_,[&](JsonObject s){o["config"].set(s["config"]);return true;});});
      mqtt_publish_("config/reported",std::string(out.c_str(),out.size()),1,true);return true;
    }
    const auto id=r["command_id"].as<std::string>(),type=r["type"].as<std::string>();
    if(!is_uuid(id)) return false;
    const auto raw=canonical(r); std::array<uint8_t,32> hash{}; mbedtls_sha256(reinterpret_cast<const uint8_t*>(raw.data()),raw.size(),hash.data(),0);
    int slot=-1; const auto now=millis();
    for(unsigned i=0;i<receipts_.size();i++) {
      auto &e=receipts_[i];
      if(e.id==id) {
        if(e.hash==hash) mqtt_publish_("ack",e.ack);
        else { auto out=json::build_json([&](JsonObject o){o["schema_version"]=1;o["command_id"]=id;o["boot_id"]=boot_id_;o["ack_seq"]=e.ack_seq+1;o["status"]="rejected";o["code"]="command_id_conflict";});mqtt_publish_("ack",std::string(out.c_str(),out.size())); }
        return true;
      }
      if(e.id.empty()||(!e.active&&now-e.at>=120000)) slot=i;
    }
    auto reject=[&](const char *code){auto out=json::build_json([&](JsonObject o){o["schema_version"]=1;o["command_id"]=id;o["boot_id"]=boot_id_;o["ack_seq"]=1;o["status"]="rejected";o["code"]=code;});const std::string ack(out.c_str(),out.size());if(slot>=0)receipts_[slot]={id,ack,hash,now,1,false};mqtt_publish_("ack",ack);return false;};
    if(updating&&type!="stop")return reject("updating");
    if(provisioning_.active() && type!="stop")return reject("provisioning_active");
    const std::string common="|schema_version|home_id|device_id|command_id|target_boot_id|type|issued_at|expires_at|source|actor_ref|group_command_id|origin_event_id|expected_config_revision|";
    const std::string extra=type=="set_position"?"|position_pct|":type=="jog"?"|direction|duration_ms|service_lease_id|":type=="calibration_action"?"|calibration_id|action|service_lease_id|direction|position_pct|confirmed|reference_only|":"";
    for(JsonPair p:r)if(common.find("|"+std::string(p.key().c_str())+"|")==std::string::npos&&extra.find("|"+std::string(p.key().c_str())+"|")==std::string::npos)return reject("payload_invalid");
    if(r["home_id"].as<std::string>()!=home_id_||r["device_id"].as<std::string>()!=device_id_) return reject("wrong_device");
    const std::string source=r["source"]|"",actor=r["actor_ref"]|"";
    if(!r["source"].is<const char*>()||!r["actor_ref"].is<const char*>()||!r["type"].is<const char*>()||!r["issued_at"].is<const char*>()||!r["expires_at"].is<const char*>())return reject("payload_invalid");
    if(std::string("|dashboard|telegram|schedule|local_group|service|voice|").find("|"+source+"|")==std::string::npos||source.empty()||actor.empty()||actor.size()>80)return reject("payload_invalid");
    for(const char *k:{"group_command_id","origin_event_id"})if(!r[k].isNull()&&!is_uuid(r[k].as<std::string>()))return reject("payload_invalid");
    const auto issued=parse_utc(r["issued_at"]|""),expires=parse_utc(r["expires_at"]|"");
    if(issued<0||expires<=issued||expires-issued>30000)return reject("payload_invalid");
    if(type!="stop") {
      if(!clock_valid_())return reject("clock_unsynced");
      timeval tv{};gettimeofday(&tv,nullptr);const int64_t utc=static_cast<int64_t>(tv.tv_sec)*1000+tv.tv_usec/1000;
      if(issued>utc+2000)return reject("issued_in_future");
      if(expires<=utc)return reject("expired");
      if(!r["expected_config_revision"].is<uint32_t>()||r["expected_config_revision"].as<uint32_t>()!=record_.revision)return reject("config_revision_mismatch");
      if(source=="schedule"&&manual_override_.active()&&(type=="open"||type=="close"||type=="set_position"))return reject("manual_override");
    }
    if(slot<0&&type!="stop")return reject("rate_limited");
    // STOP is executable even with all 128 ledger records occupied.
    if(slot<0) {if(source!="schedule")manual_action_();abort_service_();controller_.stop(now);auto out=json::build_json([&](JsonObject o){o["schema_version"]=1;o["command_id"]=id;o["boot_id"]=boot_id_;o["ack_seq"]=1;o["status"]="completed";o["code"]="motor_disabled";});mqtt_publish_("ack",std::string(out.c_str(),out.size()));return true;}
    receipts_[slot]={id,"",hash,now,0,true};
    std::string error;
    if(type=="calibration_action") {
      const std::string action=r["action"]|"";
      const std::string actions="|begin|jog_start|jog_stop|mark_closed|mark_open|measure_open_start|measure_open_stop|measure_close_start|measure_close_stop|verify_target|verify_confirm|commit|abort|";
      bool invalid_reference=false;for(JsonPair pair:r)if(std::string(pair.key().c_str())=="reference_only"&&!pair.value().is<bool>())invalid_reference=true;
      if(!is_uuid(r["calibration_id"].as<std::string>())||!is_uuid(r["service_lease_id"].as<std::string>())||action.empty()||actions.find("|"+action+"|")==std::string::npos)error="payload_invalid";
      else if(invalid_reference)error="payload_invalid";
      else if(action=="verify_confirm"&&(!r["confirmed"].is<bool>()||!r["confirmed"].as<bool>()))error="verification_required";
      else if(action=="jog_start"&&r["direction"]!="up"&&r["direction"]!="down")error="payload_invalid";
      else if(action=="begin") {r["type"]="service_begin";error=action_(r);if(error.empty()){calibration_id_=r["calibration_id"].as<std::string>();lease_id_=r["service_lease_id"].as<std::string>();}}
      else {r["type"]=(action=="measure_open_stop"||action=="measure_close_stop")?"measure_stop":action;error=action_(r);}
    } else if(type=="jog") {
      if(!wizard_.active()||r["service_lease_id"].as<std::string>()!=lease_id_||(r["direction"]!="up"&&r["direction"]!="down")||!r["duration_ms"].is<unsigned>())error="service_required";
      else error=controller_.jog(r["direction"]=="up",r["duration_ms"].as<unsigned>(),now,wizard_.lease_id())==Result::OK?"":"invalid_value";
    } else if(type=="open"||type=="close"||type=="stop"||type=="set_position"||type=="clear_fault")error=action_(r);
    else error="command_unsupported";
    if(!error.empty()){mqtt_ack_(slot,"rejected",error.c_str());return true;}
    mqtt_ack_(slot,"accepted","validated");
    if(type=="stop")mqtt_ack_(slot,"completed","motor_disabled");
    else if(controller_.moving()&&(type=="open"||type=="close"||type=="set_position"||type=="jog")) {active_receipt_=slot;active_started_=false;}
    else mqtt_ack_(slot,"completed",type=="calibration_action"?"calibration_step_applied":"no_op");
    publish_guard_state_();return true;
  });
}
}  // namespace esphome::roller_guard
