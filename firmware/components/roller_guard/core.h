#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace taron::roller {

enum class Mode { IDLE, STARTING, OPENING, CLOSING, JOGGING, CALIBRATING, FAULT, UPDATING };
enum class Result {
  OK, NO_OP, BUSY, INVALID_VALUE, CALIBRATION_REQUIRED, POSITION_UNKNOWN,
  SERVICE_REQUIRED, SERVICE_LEASE_EXPIRED, MOTION_TIMEOUT, USER_STOP,
  LINK_LOSS, TARGET_ESTIMATE_REACHED, CONFIG_CHANGED, FAULT_ACTIVE, UPDATING,
  CONTROL_LOOP_STALL
};

struct Config {
  uint32_t max_on_ms{45000};
  uint32_t dead_time_ms{300};
  uint32_t jog_step_ms{300};
  bool reverse_motor{false};
  bool stop_on_link_loss{true};
};

struct Calibration {
  uint32_t open_ms{0};
  uint32_t close_ms{0};
  uint32_t revision{0};
  bool valid(uint32_t maximum) const {
    return revision > 0 && open_ms >= 1000 && close_ms >= 1000 &&
           open_ms <= maximum && close_ms <= maximum;
  }
};

struct Outputs {
  bool standby{false};
  bool ain1{false};
  bool ain2{false};
  float pwm{0.0f};
};

class MotorSink {
 public:
  virtual ~MotorSink() = default;
  virtual void write(const Outputs &value) = 0;
};

// No asynchronous ramp callbacks exist. All motion enabling comes through
// this state machine; an independent output guard may only disable STBY.
// Times are unsigned millis; subtraction remains valid across uint32 rollover.
class Controller {
 public:
  explicit Controller(MotorSink &sink) : sink_(sink) {}

  void boot(uint32_t now) {
    updating_ = false;
    mode_ = Mode::IDLE;
    position_known_ = false;
    service_ = false;
    lease_active_ = false;
    fault_ = Result::OK;
    last_result_ = Result::OK;
    last_stop_ = now;
    have_stopped_ = true;
    generation_++;
    safe_outputs();
  }

  Result configure(const Config &value) {
    if (updating_) return Result::UPDATING;
    if (moving() || service_) return Result::BUSY;
    if (value.max_on_ms < 1000 || value.max_on_ms > 120000 ||
        value.dead_time_ms < 300 || value.dead_time_ms > 2000 ||
        value.jog_step_ms < 100 || value.jog_step_ms > 1000)
      return Result::INVALID_VALUE;
    if (calibration_.revision && value.reverse_motor != config_.reverse_motor) {
      calibration_ = {};
      position_known_ = false;
    }
    if (calibration_.revision && !calibration_.valid(value.max_on_ms))
      return Result::INVALID_VALUE;
    config_ = value;
    return Result::OK;
  }

  // Storage adapter must save and sync a validated record before calling this.
  Result install_calibration(const Calibration &value) {
    if (updating_) return Result::UPDATING;
    if (moving()) return Result::BUSY;
    if (!value.valid(config_.max_on_ms)) return Result::INVALID_VALUE;
    calibration_ = value;
    return Result::OK;
  }

  Result enter_service(uint32_t now) {
    if (updating_) return Result::UPDATING;
    if (moving() || service_) return Result::BUSY;
    if (mode_ == Mode::FAULT) return Result::FAULT_ACTIVE;
    service_ = true;
    service_started_ = now;
    service_activity_ = now;
    return Result::OK;
  }

  Result mark_reference(bool open, uint32_t now) {
    if (updating_) return Result::UPDATING;
    if (!service_) return Result::SERVICE_REQUIRED;
    if (moving()) return Result::BUSY;
    position_ = open ? 100.0f : 0.0f;
    position_known_ = true;
    service_activity_ = now;
    return Result::OK;
  }

  void leave_service(uint32_t now) {
    if (moving()) stop(now);
    service_ = false;
    lease_active_ = false;
  }

  Result move_to(float target, uint32_t now, uint32_t lease_id = 0) {
    if (updating_) return Result::UPDATING;
    if (!std::isfinite(target) || target < 0 || target > 100)
      return Result::INVALID_VALUE;
    if (mode_ == Mode::FAULT) return Result::FAULT_ACTIVE;
    if (moving() || service_) return Result::BUSY;
    if (!calibration_.valid(config_.max_on_ms)) return Result::CALIBRATION_REQUIRED;
    if (!position_known_) return Result::POSITION_UNKNOWN;
    if (std::fabs(target - position_) <= 1.0f) {
      last_result_ = Result::NO_OP;
      return Result::NO_OP;
    }
    upward_ = target > position_;
    start_position_ = position_;
    target_ = target;
    const auto full_ms = upward_ ? calibration_.open_ms : calibration_.close_ms;
    travel_ms_ = static_cast<uint32_t>(std::ceil(std::fabs(target - position_) * full_ms / 100.0));
    start_lease(lease_id, now);
    begin(now, false, false);
    return Result::OK;
  }

  Result jog(bool upward, uint32_t duration, uint32_t now, uint32_t lease_id) {
    if (updating_) return Result::UPDATING;
    if (lease_id == 0) return Result::SERVICE_REQUIRED;
    if (!service_) return Result::SERVICE_REQUIRED;
    if (mode_ == Mode::FAULT) return Result::FAULT_ACTIVE;
    if (moving()) return Result::BUSY;
    if (duration < 100 || duration > 1000) return Result::INVALID_VALUE;
    upward_ = upward;
    travel_ms_ = duration;
    position_known_ = false;
    start_lease(lease_id, now);
    begin(now, true, false);
    return Result::OK;
  }

  // Operator-supervised measurement, bounded by the same hard motor deadline.
  Result measure(bool upward, uint32_t now, uint32_t lease_id) {
    if (updating_) return Result::UPDATING;
    if (lease_id == 0) return Result::SERVICE_REQUIRED;
    if (!service_) return Result::SERVICE_REQUIRED;
    if (mode_ == Mode::FAULT) return Result::FAULT_ACTIVE;
    if (moving()) return Result::BUSY;
    upward_ = upward;
    travel_ms_ = config_.max_on_ms;
    position_known_ = false;
    start_lease(lease_id, now);
    begin(now, false, true);
    return Result::OK;
  }

  bool renew_lease(uint32_t id, uint32_t seq, uint32_t now) {
    if (!moving() || !lease_active_ || id == 0 || id != lease_id_ ||
        seq <= lease_seq_ || elapsed(now, lease_at_) >= 750)
      return false;
    lease_seq_ = seq;
    lease_at_ = now;
    service_activity_ = now;
    return true;
  }

  void stop(uint32_t now, Result reason = Result::USER_STOP) {
    if (moving() && !jog_ && !measurement_) update_position(now);
    if (moving() && measurement_) last_measurement_ms_ = energized_ ? elapsed(now, started_) : 0;
    mode_ = updating_ ? Mode::UPDATING : fault_ == Result::OK ? Mode::IDLE : Mode::FAULT;
    last_result_ = reason;
    last_stop_ = now;
    have_stopped_ = true;
    generation_++;
    lease_active_ = false;
    safe_outputs();
  }

  Result clear_fault() {
    if (updating_) return Result::UPDATING;
    if (moving()) return Result::BUSY;
    fault_ = Result::OK;
    mode_ = Mode::IDLE;
    return Result::OK;
  }
  void external_fault(Result reason,uint32_t stopped_at) {
    fault_=reason;stop(stopped_at,reason);position_known_=false;service_=false;
  }

  void link_lost(uint32_t now) {
    // Physical/local service remains usable while cloud/MQTT is unavailable.
    if (moving() && config_.stop_on_link_loss) stop(now, Result::LINK_LOSS);
  }

  void tick(uint32_t now) {
    if (updating_) return;
    if (service_ && (elapsed(now, service_started_) >= 600000 ||
                     elapsed(now, service_activity_) >= 60000)) {
      stop(now, Result::SERVICE_LEASE_EXPIRED);
      service_ = false;
      return;
    }
    if (!moving()) return;
    if (lease_active_ && elapsed(now, lease_at_) >= 750) {
      stop(now, Result::SERVICE_LEASE_EXPIRED);
      return;
    }
    // Initial dead time is electrically safe and does not count as energized.
    if (!energized_) {
      if (have_stopped_ && elapsed(now, last_stop_) < config_.dead_time_ms) return;
      started_ = now;
      energized_ = true;
    }
    const uint32_t time = elapsed(now, started_);
    if (time >= config_.max_on_ms && (measurement_ || time > travel_ms_)) {
      position_known_ = false;
      fault_ = Result::MOTION_TIMEOUT;
      stop(now, Result::MOTION_TIMEOUT);
      service_ = false;
      return;
    }
    if (!measurement_ && time >= travel_ms_) {
      if (!jog_) position_ = target_;
      stop(now, Result::TARGET_ESTIMATE_REACHED);
      return;
    }
    if (!jog_ && !measurement_) update_position(now);
    const bool ramp = !jog_;
    mode_ = measurement_ ? Mode::CALIBRATING : jog_ ? Mode::JOGGING :
            time < 550 ? Mode::STARTING : upward_ ? Mode::OPENING : Mode::CLOSING;
    Outputs out;
    out.standby = true;
    if (!ramp || time >= 150) {
      const bool physical_up = upward_ != config_.reverse_motor;
      out.ain1 = !physical_up;
      out.ain2 = physical_up;
      out.pwm = !ramp ? 0.7f : time < 350 ? 0.3f : time < 550 ? 0.7f : 1.0f;
    }
    outputs_ = out;
    sink_.write(out);
  }

  void begin_update(uint32_t now) {
    stop(now);
    service_ = false;
    updating_ = true;
    mode_ = Mode::UPDATING;
    position_known_ = false;
  }
  void update_failed(uint32_t now) {
    updating_ = false;
    mode_ = fault_ == Result::OK ? Mode::IDLE : Mode::FAULT;
    stop(now);
  }
  bool moving() const { return mode_ != Mode::IDLE && mode_ != Mode::FAULT && mode_ != Mode::UPDATING; }
  bool upward() const { return upward_; }
  bool position_known() const { return position_known_; }
  bool service_active() const { return service_; }
  bool updating() const { return updating_; }
  bool energized() const { return energized_; }
  uint32_t elapsed_motion_ms(uint32_t now) const { return energized_ ? elapsed(now, started_) : 0; }
  const Config &config() const { return config_; }
  float position() const { return position_; }
  bool target_known() const { return moving() && !jog_ && !measurement_; }
  float target() const { return target_; }
  Mode mode() const { return mode_; }
  Result last_result() const { return last_result_; }
  Result fault() const { return fault_; }
  uint32_t generation() const { return generation_; }
  uint32_t last_measurement_ms() const { return last_measurement_ms_; }
  const Outputs &outputs() const { return outputs_; }
  const Calibration &calibration() const { return calibration_; }
  void invalidate_position() { position_known_ = false; }
  void restore_calibration(const Calibration &value) { if (!moving()) { calibration_ = value; position_known_ = false; } }

 private:
  static uint32_t elapsed(uint32_t now, uint32_t before) { return now - before; }
  void safe_outputs() { outputs_ = {}; sink_.write(outputs_); }
  void begin(uint32_t now, bool jog, bool measurement) {
    jog_ = jog;
    measurement_ = measurement;
    energized_ = false;
    started_ = now;
    service_activity_ = now;
    mode_ = Mode::STARTING;
    last_result_ = Result::OK;
    generation_++;
    tick(now);
  }
  void start_lease(uint32_t id, uint32_t now) {
    lease_active_ = id != 0;
    lease_id_ = id;
    lease_seq_ = 0;
    lease_at_ = now;
  }
  void update_position(uint32_t now) {
    if (!position_known_ || !energized_) return;
    const auto full_ms = upward_ ? calibration_.open_ms : calibration_.close_ms;
    float delta = elapsed(now, started_) * 100.0f / full_ms;
    position_ = std::clamp(start_position_ + (upward_ ? delta : -delta), 0.0f, 100.0f);
    if (upward_) position_ = std::min(position_, target_);
    else position_ = std::max(position_, target_);
  }
  MotorSink &sink_;
  Config config_{};
  Calibration calibration_{};
  Outputs outputs_{};
  Mode mode_{Mode::IDLE};
  Result last_result_{Result::OK}, fault_{Result::OK};
  float position_{0}, start_position_{0}, target_{0};
  bool position_known_{false}, upward_{false}, jog_{false}, measurement_{false};
  bool service_{false}, lease_active_{false}, energized_{false}, have_stopped_{false}, updating_{false};
  uint32_t started_{0}, last_stop_{0}, travel_ms_{0}, generation_{0};
  uint32_t service_started_{0}, service_activity_{0}, last_measurement_ms_{0};
  uint32_t lease_id_{0}, lease_seq_{0}, lease_at_{0};
};

}  // namespace taron::roller
