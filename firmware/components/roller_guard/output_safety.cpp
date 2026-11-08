#include "roller_guard.h"
#include "esphome/core/hal.h"
#include "hal/gpio_ll.h"

namespace esphome::roller_guard {
using ::taron::roller::OutputWatchdog;
using ::taron::roller::Result;
void IRAM_ATTR RollerGuard::output_guard_isr_(void *arg) {
  auto *self=static_cast<RollerGuard*>(arg);
  const auto began=static_cast<uint32_t>(esp_timer_get_time()),now=output_now_ms_();
  const auto gap=now-self->output_guard_previous_ms_;self->output_guard_previous_ms_=now;
  if(gap>self->output_guard_max_gap_ms_.load(std::memory_order_relaxed))self->output_guard_max_gap_ms_.store(gap,std::memory_order_relaxed);
  portENTER_CRITICAL_ISR(&self->output_mux_);
  // GPIO10 is the non-inverted, internal STBY pin in the validated C3 profile.
  // No virtual GPIO call, logging, allocation or flash literal is used here.
  if(self->output_guard_.poll(now)!=OutputWatchdog::Fault::NONE)gpio_ll_set_level(GPIO_LL_GET_HW(0),10,0);
  portEXIT_CRITICAL_ISR(&self->output_mux_);
  const auto work=static_cast<uint32_t>(esp_timer_get_time())-began;
  if(work>self->output_guard_max_work_us_.load(std::memory_order_relaxed))self->output_guard_max_work_us_.store(work,std::memory_order_relaxed);
  self->output_guard_samples_.store(self->output_guard_samples_.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
  self->output_guard_last_sample_ms_.store(now,std::memory_order_relaxed);
}
void RollerGuard::observe_output_guard_(uint32_t now) {
  OutputWatchdog::Fault fault;
  portENTER_CRITICAL(&output_mux_);
  output_guard_.heartbeat(output_now_ms_());fault=output_guard_.fault();
  if(fault!=OutputWatchdog::Fault::NONE)standby_->turn_off();
  portEXIT_CRITICAL(&output_mux_);
  if(fault!=OutputWatchdog::Fault::NONE&&!output_fault_consumed_) {
    output_fault_consumed_=true;presence_=false;button_release_.require_release();abort_service_();
    controller_.external_fault(fault==OutputWatchdog::Fault::MAX_ON?Result::MOTION_TIMEOUT:Result::CONTROL_LOOP_STALL,now);
    event_("fault",fault==OutputWatchdog::Fault::MAX_ON?"output_max_on":"control_loop_stall");
  }
}
}  // namespace esphome::roller_guard
