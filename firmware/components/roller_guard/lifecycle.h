#pragma once
#include <cstdint>
#include <string_view>
#include <atomic>

namespace taron::roller {
class UpdateFence {
 public:
  void begin(){locked_=true;++generation_;}
  void end(){locked_=false;}
  bool allows(bool stop=false)const{return stop||!locked_.load();}
  uint32_t generation()const{return generation_.load();}
  bool current(uint32_t generation)const{return allows()&&generation==generation_.load();}
 private:
  std::atomic<bool> locked_{false};std::atomic<uint32_t> generation_{0};
};
// The OTA socket runs synchronously in App.loop. Recovery must also work if
// that loop, its scheduler, or the SDK timer task is unable to make progress.
class OtaRecovery {
 public:
  void begin(uint32_t now) {
    if(phase_.load()!=IDLE)return;
    began_=now;progress_=now;phase_=RECEIVING;
  }
  void progress(uint32_t now) {if(phase_.load()==RECEIVING)progress_=now;}
  void failed(uint32_t now) {
    if(phase_.load()!=RECEIVING)return;
    failed_=now;phase_=FAILED;
  }
  bool restart_due(uint32_t now) const {
    const auto phase=phase_.load();
    return (phase==FAILED && static_cast<uint32_t>(now-failed_.load())>=1000) ||
      (phase==RECEIVING && (static_cast<uint32_t>(now-progress_.load())>=60000 ||
                           static_cast<uint32_t>(now-began_.load())>=600000));
  }
 private:
  enum : uint32_t {IDLE,RECEIVING,FAILED};
  std::atomic<uint32_t> phase_{IDLE},began_{0},progress_{0},failed_{0};
};
class ReleaseLatch {
 public:
  void require_release(){blocked_=true;}
  bool allows(bool up,bool down){if(!blocked_)return true;if(!up&&!down)blocked_=false;return false;}
 private:bool blocked_{false};
};
inline std::string_view config_key(std::string_view key) {
  if(key=="manual_override_min")return "manual_override_minutes";
  if(key=="group_button_events")return "group_buttons";
  if(key=="state_publish_interval_ms")return "publish_interval_ms";
  return key;
}
class BootHealthGate {
 public:
  void observe(uint32_t now,bool healthy) {
    if(!healthy){started_=false;last_=now;return;}
    if(!started_ || static_cast<uint32_t>(now-last_)>100){since_=now;started_=true;}
    last_=now;
  }
  bool ready(uint32_t now) const {return started_ && static_cast<uint32_t>(now-last_)<=100 && static_cast<uint32_t>(now-since_)>=60000;}
 private:
  uint32_t since_{0},last_{0};bool started_{false};
};
class ProvisioningWindow {
 public:
  bool observe(uint32_t now,bool ap_active) {
    active_=ap_active;
    if(!ap_active){started_=expired_=false;return false;}
    if(!started_){since_=now;started_=true;}
    if(!expired_ && static_cast<uint32_t>(now-since_)>=600000){expired_=true;return true;}
    return false;
  }
  bool active() const{return active_;}
 private:
  uint32_t since_{0};bool active_{false},started_{false},expired_{false};
};
}
