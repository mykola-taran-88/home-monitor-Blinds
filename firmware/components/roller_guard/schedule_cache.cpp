#include "roller_guard.h"
#include <ctime>
#include <cstring>
#include <memory>

namespace esphome::roller_guard {
using namespace ::taron::roller;
extern const char *result_name(Result);
void RollerGuard::cache_setup_(){
  cache_preferences_[0]=global_preferences->make_preference<ScheduleCache>(0x54414331u,true);
  cache_preferences_[1]=global_preferences->make_preference<ScheduleCache>(0x54414332u,true);
  ScheduleCache a{},b{};
  const bool av=cache_preferences_[0].load(&a)&&cache_record_valid(a),bv=cache_preferences_[1].load(&b)&&cache_record_valid(b);
  if(av||bv){cache_bank_=bv&&(!av||b.storage_revision>a.storage_revision)?1:0;schedule_cache_=cache_bank_?b:a;}
}
bool RollerGuard::cache_persist_(const ScheduleCache &candidate){
  if(!cache_plan_valid(candidate)||schedule_cache_.storage_revision==UINT32_MAX)return false;
  // Avoid nesting three ~2 KiB records on the ESPHome main-task stack.
  auto value=std::make_unique<ScheduleCache>(candidate),check=std::make_unique<ScheduleCache>();
  value->storage_revision=schedule_cache_.storage_revision+1;value->checksum=cache_crc(*value);
  const unsigned bank=1-cache_bank_;
  if(!cache_preferences_[bank].save(value.get())||!global_preferences->sync()||
     !cache_preferences_[bank].load(check.get())||!cache_record_valid(*check)||std::memcmp(value.get(),check.get(),sizeof(ScheduleCache)))return false;
  schedule_cache_=*check;cache_bank_=bank;return true;
}
void RollerGuard::cache_receive_(JsonObject r){
  if(r["schema_version"]!=1||r["target_boot_id"].as<std::string>()!=boot_id_||!clock_valid_())return;
  if(!r["revision"].is<uint32_t>()||!r["issued_at_s"].is<uint32_t>()||!r["valid_until_s"].is<uint32_t>()||
     !r["enabled"].is<bool>()||!r["entries"].is<JsonArray>())return;
  const uint32_t revision=r["revision"].as<uint32_t>(),utc=std::time(nullptr);
  if(revision<=schedule_cache_.revision||r["issued_at_s"].as<uint32_t>()>utc+2||
     r["valid_until_s"].as<uint32_t>()<=utc||controller_.moving()||wizard_.active()||!update_fence_.allows())return;
  ScheduleCache next{};next.revision=revision;next.issued_s=r["issued_at_s"];
  next.valid_until_s=r["valid_until_s"];next.enabled=r["enabled"].as<bool>();
  next.local_enabled=schedule_cache_.local_enabled;next.last_attempt_s=schedule_cache_.last_attempt_s;
  JsonArray rows=r["entries"].as<JsonArray>();if(rows.size()>32)return;next.count=rows.size();
  unsigned i=0;for(JsonVariant v:rows){
    if(!v.is<JsonArray>())return;
    JsonArray row=v.as<JsonArray>();
    if(row.size()!=6||!row[0].is<const char*>()||std::strlen(row[0].as<const char*>())!=36)return;
    for(unsigned k=1;k<6;k++)if(!row[k].is<uint32_t>())return;
    auto &e=next.entries[i++];std::memcpy(e.id,row[0].as<const char*>(),36);
    e.run_s=row[1];e.position=row[2];e.config_revision=row[3];e.end_s=row[4];e.grace_s=row[5];
  }
  if(cache_persist_(next)){cache_last_result_="synchronized";event_("schedule_cache_synced","durable_plan");publish_guard_state_();}
  else cache_last_result_="cache_storage_or_payload_error";
}
void RollerGuard::cache_state_(JsonObject root){
  auto c=root["schedule_cache"].to<JsonObject>();c["supported"]=true;c["revision"]=schedule_cache_.revision;
  c["enabled"]=bool(schedule_cache_.enabled);c["local_enabled"]=bool(schedule_cache_.local_enabled);
  c["valid_until_s"]=schedule_cache_.valid_until_s;c["entries"]=schedule_cache_.count;
  c["clock_valid"]=clock_valid_();c["last_attempt_s"]=schedule_cache_.last_attempt_s;
  c["last_id"]=cache_last_id_;c["last_result"]=cache_last_result_;c["executing"]=cache_motion_;
  uint32_t next=0;for(unsigned i=0;i<schedule_cache_.count;i++)if(schedule_cache_.entries[i].run_s>schedule_cache_.last_attempt_s){next=schedule_cache_.entries[i].run_s;break;}
  c["next_run_s"]=next;
}
void RollerGuard::cache_tick_(){
  if(cache_motion_&&!controller_.moving()){
    cache_motion_=false;cache_last_result_=result_name(controller_.last_result());
    event_("cached_schedule_finished",cache_last_result_.c_str());publish_guard_state_();
  }
  if(!clock_valid_()||!schedule_cache_.revision)return;
  if(cache_deferred_consume_s_&&!controller_.moving()){
    ScheduleCache consumed=schedule_cache_;consumed.last_attempt_s=cache_deferred_consume_s_;
    if(!cache_persist_(consumed)){cache_last_result_="cache_storage_error";return;}
    cache_deferred_consume_s_=0;cache_last_result_="busy_skipped";
  }
  const uint32_t utc=std::time(nullptr);const int index=cache_due(schedule_cache_,utc);if(index<0)return;
  const CachedRun entry=schedule_cache_.entries[index];
  if(controller_.moving()){
    // Never write flash underneath an active drive. Remember a skip, not a delayed move.
    for(unsigned i=0;i<schedule_cache_.count;i++)if(schedule_cache_.entries[i].run_s<=utc)
      cache_deferred_consume_s_=std::max(cache_deferred_consume_s_,schedule_cache_.entries[i].run_s);
    cache_last_result_="busy_skipped";return;
  }
  const bool busy=controller_.moving()||wizard_.active()||provisioning_.active()||!update_fence_.allows();
  std::string reason=cache_skip_reason(schedule_cache_,entry,utc,true,boot_confirmed_,busy,manual_override_.active(),record_.revision);
  // Commit the attempt before touching outputs. A reset can lose one run, never repeat it.
  ScheduleCache next=schedule_cache_;next.last_attempt_s=entry.run_s;
  if(!cache_persist_(next)){cache_last_result_="cache_storage_error";return;}
  cache_last_id_=entry.id;
  if(reason.empty()){
    // The durable journal was written with outputs OFF and may take >30 ms.
    // Observe real main-loop progress before arming a new drive. heartbeat()
    // polls first and cannot clear a prior latched fault or forgive an active stall.
    observe_output_guard_(millis());
    auto body=json::build_json([&](JsonObject r){r["type"]="set_position";r["position_pct"]=entry.position;r["source"]="schedule";});
    json::parse_json(std::string(body.c_str(),body.size()),[&](JsonObject r){reason=action_(r);return true;});
  }
  cache_motion_=reason.empty()&&controller_.moving();
  cache_last_result_=reason.empty()?(cache_motion_?"started":"no_op"):reason;
  auto event=json::build_json([&](JsonObject r){r["schema_version"]=1;r["home_id"]=home_id_;r["device_id"]=device_id_;r["boot_id"]=boot_id_;
    r["event_id"]=uuid_();r["type"]="cached_schedule_attempt";r["occurrence_id"]=entry.id;r["detail"]=cache_last_result_;r["run_at_s"]=entry.run_s;r["occurred_at_ms"]=static_cast<int64_t>(utc)*1000;});
  mqtt_publish_("event",std::string(event.c_str(),event.size()));publish_guard_state_();
}
} // namespace esphome::roller_guard
