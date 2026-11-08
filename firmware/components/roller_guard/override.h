#pragma once
#include <cstdint>
#include <string>

namespace taron::roller {
// A local manual action wins over a delayed cloud clear that has not observed
// that action's capability. Expiration depends on monotonic time, even before NTP.
class ManualOverride {
 public:
  void manual(const std::string &event_id,uint32_t minutes,uint32_t now,uint32_t utc=0) {
    event_id_=event_id;at_=now;duration_ms_=minutes*60000u;active_=duration_ms_>0;
    until_=active_&&utc?utc+minutes*60u:0;
  }
  void tick(uint32_t now,uint32_t utc=0) {
    if(active_&&now-at_>=duration_ms_) {active_=false;until_=0;}
    if(active_&&!until_&&utc)until_=utc+remaining_s(now);
  }
  bool synchronize(const std::string &observed_event,uint32_t until,uint32_t utc,uint32_t now) {
    if(!utc||observed_event!=event_id_||static_cast<uint64_t>(until)>static_cast<uint64_t>(utc)+86400)return false;
    at_=now;duration_ms_=until>utc?(until-utc)*1000u:0;active_=duration_ms_>0;until_=active_?until:0;return true;
  }
  uint32_t remaining_s(uint32_t now) const {return active_&&now-at_<duration_ms_?(duration_ms_-(now-at_)+999)/1000:0;}
  bool active() const {return active_;}
  uint32_t until() const {return until_;}
  const std::string &event_id() const {return event_id_;}
 private:
  std::string event_id_;
  uint32_t at_{0},duration_ms_{0},until_{0};
  bool active_{false};
};
}
