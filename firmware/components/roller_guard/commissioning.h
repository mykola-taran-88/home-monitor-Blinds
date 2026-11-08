#pragma once
#include "core.h"
#include <array>

namespace taron::roller {
enum class Stage { NONE, REFERENCE, OPEN_READY, OPEN_MOVING, CLOSE_READY, CLOSE_MOVING, VERIFY, SAVED, ABORTED };
enum class WizardResult { OK, INVALID_STEP, BUSY, INVALID_DURATION, INCONSISTENT_TIMES, VERIFICATION_REQUIRED, EXPIRED };

// No hardware/network dependencies: the exact commissioning state machine runs
// in the host acceptance tests and on the ESP32.
class Commissioning {
 public:
  explicit Commissioning(Controller &controller) : controller_(controller) {}
  bool begin(uint32_t now, uint32_t lease_id, bool reference_only = false) {
    if (active() || lease_id == 0 || controller_.enter_service(now) != Result::OK) return false;
    stage_ = Stage::REFERENCE; lease_id_ = lease_id; sequence_ = 0;
    started_ = now; last_activity_ = now; reference_only_ = reference_only;
    opens_ = {}; closes_ = {}; open_count_ = close_count_ = 0; verified_ = false;
    verification_step_ = 0; pending_verification_ = false; original_ = controller_.calibration();
    return true;
  }
  bool renew(uint32_t sequence, uint32_t now) {
    if (!active() || sequence <= sequence_) return false;
    if (controller_.moving() && !controller_.renew_lease(lease_id_, sequence, now)) return false;
    sequence_ = sequence; last_activity_ = now; return true;
  }
  bool jog(bool up, uint32_t now) {
    if (!active() || (stage_ != Stage::REFERENCE && stage_ != Stage::VERIFY)) return false;
    if (!controller_.service_active() && controller_.enter_service(now) != Result::OK) return false;
    if(stage_ == Stage::VERIFY) { verified_=false; verification_step_=0; pending_verification_=false; }
    last_activity_ = now;
    // Always starts a fresh lease; caller's monotonically increasing sequence
    // remains accepted because the core only resets its own sequence to zero.
    return controller_.jog(up, controller_.config().jog_step_ms, now, lease_id_) == Result::OK;
  }
  bool mark(bool open, uint32_t now) {
    if (!active() || controller_.moving()) return false;
    if (stage_ != Stage::REFERENCE && stage_ != Stage::VERIFY) return false;
    if (!reference_only_ && stage_ == Stage::REFERENCE && open) return false;
    if (!reference_only_ && stage_ == Stage::VERIFY && open) return false;
    if (!controller_.service_active() && controller_.enter_service(now) != Result::OK) return false;
    if (controller_.mark_reference(open, now) != Result::OK) return false;
    if(stage_==Stage::VERIFY){verification_step_=0;verified_=false;pending_verification_=false;}
    last_activity_ = now;
    if (reference_only_) {
      controller_.leave_service(now); stage_ = Stage::SAVED;
    } else if (stage_ == Stage::REFERENCE) stage_ = Stage::OPEN_READY;
    return true;
  }
  bool measure(bool up, uint32_t now) {
    if (!active() || (up ? stage_ != Stage::OPEN_READY : stage_ != Stage::CLOSE_READY)) return false;
    if (controller_.measure(up, now, lease_id_) != Result::OK) return false;
    stage_ = up ? Stage::OPEN_MOVING : Stage::CLOSE_MOVING;
    last_activity_ = now; return true;
  }
  WizardResult finish_measure(uint32_t now) {
    if ((stage_ != Stage::OPEN_MOVING && stage_ != Stage::CLOSE_MOVING) || !controller_.moving()) return WizardResult::INVALID_STEP;
    const bool up = stage_ == Stage::OPEN_MOVING;
    controller_.stop(now);
    const auto duration = controller_.last_measurement_ms();
    if (duration < 1000 || duration >= controller_.config().max_on_ms) {
      opens_ = {}; closes_ = {}; open_count_ = close_count_ = 0;
      stage_ = Stage::REFERENCE; return WizardResult::INVALID_DURATION;
    }
    if (up) opens_[open_count_++] = duration; else closes_[close_count_++] = duration;
    controller_.mark_reference(up, now);
    stage_ = up ? Stage::CLOSE_READY : close_count_ == 3 ? Stage::VERIFY : Stage::OPEN_READY;
    last_activity_ = now;
    if (stage_ == Stage::VERIFY && (!consistent(opens_) || !consistent(closes_))) {
      stage_ = Stage::ABORTED; controller_.leave_service(now); return WizardResult::INCONSISTENT_TIMES;
    }
    return WizardResult::OK;
  }
  Calibration candidate() const { return {median(opens_), median(closes_), original_.revision + 1}; }
  bool verified() const { return verified_; }
  bool verify_target(unsigned target, uint32_t now) {
    if (stage_ != Stage::VERIFY || controller_.moving() || verification_step_>=8 || target!=verification_path_[verification_step_]) return false;
    if(verification_step_==0&&(!controller_.position_known()||controller_.position()>1))return false;
    // Install in RAM only for supervised verification; adapter restores the old
    // calibration on abort and persists only an explicit successful commit.
    if (controller_.install_calibration(candidate()) != Result::OK) return false;
    controller_.leave_service(now);
    const auto result = controller_.move_to(static_cast<float>(target), now, lease_id_);
    if (result == Result::OK) pending_verification_ = true;
    else if (result == Result::NO_OP) return false;
    return result == Result::OK || result == Result::NO_OP;
  }
  bool confirm_verification(uint32_t now) {
    if (stage_ != Stage::VERIFY || controller_.moving() || verification_step_ != 8) return false;
    verified_ = true; last_activity_ = now; return true;
  }
  bool ready_to_commit() const { return stage_ == Stage::VERIFY && verified_ && !controller_.moving(); }
  void committed(uint32_t now) { controller_.leave_service(now); stage_ = Stage::SAVED; }
  void abort(uint32_t now) { controller_.stop(now); controller_.leave_service(now); controller_.restore_calibration(original_); stage_ = Stage::ABORTED; }
  void tick(uint32_t now) {
    if (!active()) return;
    if (controller_.updating() || controller_.fault() != Result::OK || now - started_ >= 600000 || now - last_activity_ >= 60000) { abort(now); return; }
    if ((stage_ == Stage::OPEN_MOVING || stage_ == Stage::CLOSE_MOVING) && !controller_.moving()) abort(now);
    if (pending_verification_ && !controller_.moving()) {
      if (controller_.last_result() != Result::TARGET_ESTIMATE_REACHED) { abort(now); return; }
      ++verification_step_; pending_verification_ = false;
    }
  }
  bool active() const { return stage_ != Stage::NONE && stage_ != Stage::SAVED && stage_ != Stage::ABORTED; }
  Stage stage() const { return stage_; }
  unsigned open_count() const { return open_count_; }
  unsigned close_count() const { return close_count_; }
  unsigned verification_step() const { return verification_step_; }
  int next_verification_target() const { return verification_step_<8?verification_path_[verification_step_]:-1; }
  uint32_t lease_id() const { return lease_id_; }
  static uint32_t median(std::array<uint32_t,3> v) { std::sort(v.begin(),v.end()); return v[1]; }
  static bool consistent(const std::array<uint32_t,3> &v) {
    const auto bounds = std::minmax_element(v.begin(),v.end());
    return *bounds.first >= 1000 && (*bounds.second - *bounds.first) * 10 <= median(v);
  }
 private:
  Controller &controller_;
  Stage stage_{Stage::NONE};
  std::array<uint32_t,3> opens_{}, closes_{};
  static constexpr std::array<unsigned,8> verification_path_{25,50,75,100,75,50,25,0};
  unsigned open_count_{0}, close_count_{0}, verification_step_{0};
  Calibration original_{};
  uint32_t lease_id_{0}, sequence_{0}, started_{0}, last_activity_{0};
  bool reference_only_{false}, verified_{false}, pending_verification_{false};
};
}  // namespace taron::roller
