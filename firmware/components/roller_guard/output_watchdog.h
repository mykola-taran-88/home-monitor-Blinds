#pragma once
#include <cstdint>
#define TARON_OUTPUT_INLINE __attribute__((always_inline)) inline

namespace taron::roller {
// All accesses are serialized by the adapter's short output spinlock. The
// independent IRAM ISR only samples this class and can disable STBY; it cannot
// start motion, modify the controller, or perform network/flash operations.
class OutputWatchdog {
 public:
  enum class Fault { NONE, LOOP_STALL, MAX_ON };
  static constexpr uint32_t HEARTBEAT_LIMIT_MS=30;
  TARON_OUTPUT_INLINE void heartbeat(uint32_t now) { poll(now);last_loop_=now; }
  TARON_OUTPUT_INLINE bool drive(bool enabled,uint32_t now,uint32_t max_on_ms) {
    if(!enabled){armed_=false;return false;}
    poll(now);
    if(fault_!=Fault::NONE)return false;
    if(now-last_loop_>=HEARTBEAT_LIMIT_MS){trip(Fault::LOOP_STALL,now);return false;}
    if(!armed_){armed_=true;started_=now;maximum_=max_on_ms;}
    return true;
  }
  TARON_OUTPUT_INLINE Fault poll(uint32_t now) {
    if(armed_){
      if(now-started_>=maximum_)trip(Fault::MAX_ON,now);
      else if(now-last_loop_>=HEARTBEAT_LIMIT_MS)trip(Fault::LOOP_STALL,now);
    }
    return fault_;
  }
  TARON_OUTPUT_INLINE bool clear(uint32_t now) {
    if(armed_)return false;
    fault_=Fault::NONE;last_loop_=now;return true;
  }
  TARON_OUTPUT_INLINE bool armed() const{return armed_;}
  TARON_OUTPUT_INLINE Fault fault() const{return fault_;}
  TARON_OUTPUT_INLINE uint32_t tripped_at() const{return tripped_at_;}
 private:
  TARON_OUTPUT_INLINE void trip(Fault fault,uint32_t now){fault_=fault;tripped_at_=now;armed_=false;}
  uint32_t last_loop_{0},started_{0},maximum_{45000},tripped_at_{0};
  bool armed_{false};Fault fault_{Fault::NONE};
};
}
#undef TARON_OUTPUT_INLINE
