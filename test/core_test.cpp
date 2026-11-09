#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../firmware/components/roller_guard/core.h"
#include "../firmware/components/roller_guard/commissioning.h"
#include "../firmware/components/roller_guard/storage.h"
#include "../firmware/components/roller_guard/override.h"
#include "../firmware/components/roller_guard/lifecycle.h"
#include "../firmware/components/roller_guard/output_watchdog.h"
#include "../firmware/components/roller_guard/schedule_cache.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <limits>
#include <vector>

using namespace taron::roller;
struct Sink : MotorSink {
  Outputs latest{};
  std::vector<Outputs> writes;
  void write(const Outputs &value) override { latest = value; writes.push_back(value); }
  bool safe() const { return !latest.standby && !latest.ain1 && !latest.ain2 && latest.pwm == 0; }
};
void ready(Controller &c, uint32_t now = 0) {
  c.boot(now);
  assert(c.install_calibration({20000,18000,1}) == Result::OK);
  assert(c.enter_service(now) == Result::OK);
  assert(c.mark_reference(false, now) == Result::OK);
  c.leave_service(now);
}
int main() {
  unsigned checks = 0;
  {
    OutputWatchdog guard;guard.heartbeat(0);
    // An idle flash commit is allowed to take time before a new scheduled start.
    guard.heartbeat(150);assert(guard.drive(true,150,45000));checks++;
    // The same observation must never forgive a stall of an already active motor.
    guard.heartbeat(181);assert(guard.fault()==OutputWatchdog::Fault::LOOP_STALL);checks++;
    assert(!guard.drive(true,181,45000));checks++;
  }
  {
    ScheduleCache c;c.storage_revision=1;c.revision=1;c.issued_s=1800000000;
    c.valid_until_s=c.issued_s+86400;c.enabled=1;c.count=2;
    for(unsigned i=0;i<2;i++){
      auto &e=c.entries[i];std::strcpy(e.id,i?"22222222-2222-4222-a222-222222222222":"11111111-1111-4111-a111-111111111111");
      e.run_s=c.issued_s+600+i*600;e.end_s=e.run_s+75;e.position=i?0:100;e.config_revision=1;e.grace_s=30;
    }
    c.checksum=cache_crc(c);assert(cache_record_valid(c));checks++;
    assert(cache_due(c,c.issued_s)==-1);checks++;
    assert(cache_due(c,c.entries[0].run_s)==0);checks++;
    assert(!*cache_skip_reason(c,c.entries[0],c.entries[0].run_s,true,true,false,false,1));checks++;
    assert(std::string(cache_skip_reason(c,c.entries[0],c.entries[0].run_s,false,true,false,false,1))=="clock_unsynced");checks++;
    assert(std::string(cache_skip_reason(c,c.entries[0],c.entries[0].run_s,true,true,false,true,1))=="manual_override");checks++;
    assert(std::string(cache_skip_reason(c,c.entries[0],c.entries[0].run_s,true,true,true,false,1))=="busy");checks++;
    assert(std::string(cache_skip_reason(c,c.entries[0],c.entries[0].run_s,true,true,false,false,2))=="config_revision_mismatch");checks++;
    assert(std::string(cache_skip_reason(c,c.entries[0],c.entries[0].run_s+31,true,true,false,false,1))=="cache_misfire");checks++;
    assert(std::string(cache_skip_reason(c,c.entries[0],c.valid_until_s,true,true,false,false,1))=="cache_expired");checks++;
    c.last_attempt_s=c.entries[0].run_s;c.checksum=cache_crc(c);
    const ScheduleCache after_reboot=c;assert(cache_due(after_reboot,c.entries[0].run_s+20)==-1);checks++;
    assert(cache_due(after_reboot,c.entries[1].run_s)==1);checks++;
    c.local_enabled=0;assert(std::string(cache_skip_reason(c,c.entries[1],c.entries[1].run_s,true,true,false,false,1))=="cache_disabled");checks++;
    c.local_enabled=1;c.entries[0].position=101;assert(!cache_plan_valid(c));checks++;
    c.entries[0].position=100;c.entries[1].run_s=c.entries[0].run_s;assert(!cache_plan_valid(c));checks++;
    c.entries[1].run_s+=600;c.checksum=cache_crc(c);c.entries[0].end_s++;assert(!cache_record_valid(c));checks++;
    c.entries[0].end_s--;c.entries[0].id[36]='x';assert(!cache_record_valid(c));checks++;
  }
  {
    Sink s; Controller c(s); c.boot(0);
    assert(s.safe()); assert(!c.position_known());
    assert(c.move_to(100,1000) == Result::CALIBRATION_REQUIRED);
    assert(c.install_calibration({20000,18000,1}) == Result::OK);
    assert(c.move_to(100,1000) == Result::POSITION_UNKNOWN);
    assert(c.mark_reference(false,1000) == Result::SERVICE_REQUIRED);
    checks++;
  }
  // Stop during EVERY millisecond of the start ramp, not only after full speed.
  for (uint32_t phase=0; phase<=600; phase++) {
    Sink s; Controller c(s); ready(c);
    assert(c.move_to(100,1000) == Result::OK);
    c.tick(1000+phase);
    const auto generation = c.generation();
    c.stop(1000+phase);
    assert(c.generation() > generation); assert(s.safe());
    for (uint32_t after=10;after<=2500;after+=10) {
      c.tick(1000+phase+after); assert(s.safe()); assert(!c.moving());
    }
    checks++;
  }
  {
    Sink s; Controller c(s); ready(c);
    assert(c.move_to(100,1000)==Result::OK); c.tick(1550);
    assert(s.latest.pwm==1.0f);
    assert(c.move_to(0,1600)==Result::BUSY);
    c.stop(1600); assert(s.safe());
    assert(c.move_to(0,1700)==Result::OK);
    assert(s.safe()); c.tick(1899); assert(s.safe());
    c.tick(1900); assert(s.latest.standby);
    c.tick(2300); assert(s.latest.ain1 && !s.latest.ain2);
    checks++;
  }
  {
    Sink s; Controller c(s); ready(c);
    assert(c.move_to(50,1000)==Result::OK); c.tick(6000);
    assert(std::fabs(c.position()-25)<0.01);
    c.tick(11000); assert(!c.moving()); assert(s.safe());
    assert(std::fabs(c.position()-50)<0.01);
    assert(c.last_result()==Result::TARGET_ESTIMATE_REACHED);
    assert(c.move_to(50,12000)==Result::NO_OP);
    checks++;
  }
  {
    Sink s; Controller c(s); ready(c);
    assert(c.move_to(std::numeric_limits<float>::quiet_NaN(),1000)==Result::INVALID_VALUE);
    assert(c.move_to(-1,1000)==Result::INVALID_VALUE);
    assert(c.move_to(101,1000)==Result::INVALID_VALUE);
    assert(s.safe()); checks++;
  }
  {
    Sink s; Controller c(s); c.boot(0); Config cfg; cfg.max_on_ms=1000;
    assert(c.configure(cfg)==Result::OK); assert(c.enter_service(1000)==Result::OK);
    assert(c.measure(true,1000,42)==Result::OK);
    c.renew_lease(42,1,1500); c.tick(2000);
    assert(s.safe()); assert(c.mode()==Mode::FAULT);
    assert(c.fault()==Result::MOTION_TIMEOUT);
    assert(c.move_to(100,2100)==Result::FAULT_ACTIVE);
    assert(c.clear_fault()==Result::OK); assert(s.safe()); assert(!c.position_known());
    checks++;
  }
  {
    Sink s; Controller c(s); c.boot(0); c.enter_service(1000);
    assert(c.measure(true,1000,42)==Result::OK);
    for(uint32_t i=1;i<=150;i++) {
      const auto now=1000+i*250;
      assert(c.renew_lease(42,i,now)); c.tick(now); assert(c.moving());
    }
    // A duplicate is not a renewal and cannot postpone the 750 ms stop.
    assert(!c.renew_lease(42,150,38999)); c.tick(39250);
    assert(!c.moving()); assert(s.safe());
    assert(c.last_result()==Result::SERVICE_LEASE_EXPIRED);
    assert(!c.renew_lease(42,151,39500)); c.tick(40000); assert(s.safe());
    checks++;
  }
  {
    Sink s; Controller c(s); ready(c); c.move_to(100,1000); c.tick(2500);
    c.link_lost(2600); assert(s.safe());
    assert(c.last_result()==Result::LINK_LOSS); c.tick(4000); assert(s.safe()); checks++;
  }
  {
    Sink s; Controller c(s); ready(c); c.enter_service(1000);
    assert(c.jog(true,300,1000,42)==Result::OK); c.tick(1300);
    assert(s.safe()); assert(!c.position_known());
    c.leave_service(1300); assert(c.move_to(100,1700)==Result::POSITION_UNKNOWN); checks++;
  }
  {
    Sink s; Controller c(s); ready(c); c.move_to(100,1000); c.tick(2000);
    c.boot(2001); assert(s.safe()); assert(!c.position_known());
    assert(c.calibration().revision==1); c.tick(5000); assert(s.safe()); checks++;
  }
  {
    Sink s; Controller c(s); ready(c,0xfffffff0u);
    const uint32_t begin=0x150u;
    assert(c.move_to(100,begin)==Result::OK); c.tick(begin+5000);
    assert(std::fabs(c.position()-25)<0.01); c.stop(begin+5001); assert(s.safe()); checks++;
  }
  {
    Sink s; Controller c(s); ready(c); Config cfg; cfg.reverse_motor=true;
    assert(c.configure(cfg)==Result::OK); assert(c.calibration().revision==0);
    assert(!c.position_known()); assert(s.safe()); checks++;
  }
  {
    Sink s; Controller c(s); ready(c); c.enter_service(1000); c.tick(61000);
    assert(!c.service_active()); assert(s.safe()); checks++;
  }
  {
    Sink s; Controller c(s); ready(c); c.move_to(100,1000); c.tick(1500); c.begin_update(1550);
    assert(s.safe()&&c.mode()==Mode::UPDATING&&!c.position_known());
    assert(c.move_to(100,1600)==Result::UPDATING); assert(c.enter_service(1600)==Result::UPDATING);
    assert(c.jog(true,300,1600,42)==Result::UPDATING); assert(c.measure(true,1600,42)==Result::UPDATING);
    assert(c.mark_reference(false,1600)==Result::UPDATING); assert(c.clear_fault()==Result::UPDATING);
    assert(c.configure({})==Result::UPDATING); assert(c.install_calibration({2000,2000,2})==Result::UPDATING);
    c.stop(1700); c.tick(5000); assert(s.safe()&&c.mode()==Mode::UPDATING);
    c.update_failed(5100); c.tick(6000); assert(s.safe()&&!c.moving()&&!c.position_known()); checks++;
  }
  {
    Sink s; Controller c(s); ready(c); c.enter_service(1000);
    assert(c.jog(true,300,1000,0)==Result::SERVICE_REQUIRED);
    assert(c.measure(true,1000,0)==Result::SERVICE_REQUIRED); assert(s.safe()); checks++;
  }
  {
    Sink s; Controller c(s); c.boot(0); Commissioning w(c); uint32_t now=1000,seq=0;
    assert(w.begin(now,42)); assert(!w.begin(now,43)); assert(!w.mark(true,now)); assert(w.mark(false,now));
    auto advance=[&](unsigned duration){for(unsigned n=0;n<duration;n+=100){now+=100;assert(w.renew(++seq,now));c.tick(now);w.tick(now);}};
    for(unsigned n=0;n<3;n++) {
      now+=400; assert(w.measure(true,now)); advance(2000); assert(w.finish_measure(now)==WizardResult::OK);
      now+=400; assert(w.measure(false,now)); advance(1800); assert(w.finish_measure(now)==WizardResult::OK);
    }
    assert(w.open_count()==3&&w.close_count()==3&&w.stage()==Stage::VERIFY);
    assert(w.candidate().open_ms==2000&&w.candidate().close_ms==1800); assert(!w.ready_to_commit());
    assert(!w.verify_target(50,now));
    for(unsigned target:{25,50,75,100,75,50,25,0}) {
      now+=400; assert(w.verify_target(target,now));
      while(c.moving())advance(100);
      w.tick(now); assert(w.active());
      if(w.verification_step()==4)assert(!w.confirm_verification(now));
    }
    assert(w.confirm_verification(now)); assert(w.ready_to_commit()); w.committed(now);
    assert(!w.active()&&s.safe()); checks++;
  }
  {
    Sink s; Controller c(s); ready(c); Commissioning w(c); assert(w.begin(1000,42));
    assert(w.jog(true,1100)); c.tick(1850); w.tick(1850); assert(s.safe());
    assert(!c.renew_lease(42,1,1900)); w.abort(1900); assert(c.calibration().revision==1&&!c.position_known());
    assert(w.begin(2000,43,true));assert(w.mark(false,2000)); assert(!w.active()&&c.position_known()); checks++;
  }
  {
    Sink s; Controller c(s); ready(c); Commissioning w(c); assert(w.begin(1000,42));
    w.tick(61000); assert(!w.active()&&s.safe()&&!c.position_known()); checks++;
  }
  {
    Record original; original.revision=1; original.checksum=record_crc(original); assert(record_valid(original));
    for(size_t i=0;i<sizeof(Record);i++) {Record corrupt=original; reinterpret_cast<uint8_t*>(&corrupt)[i]^=1;assert(!record_valid(corrupt));checks++;}
    assert(Commissioning::consistent({2000,2000,2200})); assert(!Commissioning::consistent({2000,2000,2201}));checks++;
  }
  {
    ManualOverride pause;pause.manual("local-A",60,100);assert(pause.active()&&pause.until()==0);
    pause.tick(10100,1000000);assert(pause.remaining_s(10100)==3590&&pause.until()==1003590);
    assert(pause.synchronize("local-A",0,1000000,10100)&&!pause.active());
    pause.manual("local-B",60,10200,1000001);
    assert(!pause.synchronize("local-A",0,1000001,10300));assert(pause.active());
    assert(pause.synchronize("local-B",1000121,1000001,10300));assert(pause.remaining_s(10300)==120);
    assert(!pause.synchronize("local-B",1100000,1000001,10400));
    pause.tick(130300,1000121);assert(!pause.active()&&pause.until()==0);checks++;
  }
  {
    ManualOverride pause;pause.manual("wrap",1,0xfffffff0u);pause.tick(0x0000ea50u);assert(!pause.active());
    pause.manual("disabled",0,100,1000000);assert(!pause.active()&&pause.event_id()=="disabled");checks++;
  }
  {
    BootHealthGate gate;
    for(uint32_t now=0;now<=60000;now+=10)gate.observe(now,true);
    assert(gate.ready(60000));assert(!gate.ready(60101));checks++;
    gate.observe(60110,true);assert(!gate.ready(60110));
    for(uint32_t now=60120;now<=120110;now+=10)gate.observe(now,true);
    assert(gate.ready(120110));gate.observe(120120,false);assert(!gate.ready(120120));checks++;
    for(uint32_t now=120130;now<180130;now+=10)gate.observe(now,true);
    assert(!gate.ready(180120));gate.observe(180130,true);assert(gate.ready(180130));checks++;
    BootHealthGate wrap;
    for(uint32_t delta=0;delta<=60000;delta+=10)wrap.observe(0xfffffff0u+delta,true);
    assert(wrap.ready(0xfffffff0u+60000u));checks++;
    ProvisioningWindow ap;assert(!ap.observe(100,true));assert(ap.active());
    assert(!ap.observe(600099,true));assert(ap.observe(600100,true));assert(!ap.observe(600101,true));
    assert(!ap.observe(600102,false)&&!ap.active());assert(!ap.observe(700000,true));assert(ap.observe(1300000,true));checks++;
    assert(config_key("manual_override_min")=="manual_override_minutes");
    assert(config_key("group_button_events")=="group_buttons");
    assert(config_key("state_publish_interval_ms")=="publish_interval_ms");
    assert(config_key("reverse_motor")=="reverse_motor");checks++;
    UpdateFence fence;const auto old=fence.generation();assert(fence.current(old));
    fence.begin();assert(!fence.allows()&&fence.allows(true)&&!fence.current(old));
    const auto during=fence.generation();assert(!fence.current(during));
    fence.end();assert(fence.current(during)&&!fence.current(old));checks++;
    ReleaseLatch release;assert(release.allows(true,false));release.require_release();
    assert(!release.allows(true,false)&&!release.allows(true,true));assert(!release.allows(false,false));assert(release.allows(true,false));checks++;
  }
  {
    OtaRecovery recovery;
    recovery.failed(100);recovery.progress(200);assert(!recovery.restart_due(1000000));checks++;
    recovery.begin(100);assert(!recovery.restart_due(60099));assert(recovery.restart_due(60100));checks++;
    recovery.progress(59000);assert(!recovery.restart_due(60100));assert(recovery.restart_due(119000));checks++;
    recovery.failed(60000);recovery.progress(60500);recovery.failed(60999);
    assert(!recovery.restart_due(60999));assert(recovery.restart_due(61000));checks++;
    recovery.begin(61000);assert(recovery.restart_due(61000));checks++;
    OtaRecovery wrap;wrap.begin(0xfffffff0u);wrap.failed(0xfffffff0u);
    assert(!wrap.restart_due(0x3d7u));assert(wrap.restart_due(0x3d8u));checks++;
    OtaRecovery slow;slow.begin(0);
    for(uint32_t now=10000;now<600000;now+=10000){slow.progress(now);assert(!slow.restart_due(now));}
    slow.progress(600000);assert(slow.restart_due(600000));checks++;
  }
  {
    using F=OutputWatchdog::Fault;
    OutputWatchdog output;output.heartbeat(1000);assert(output.drive(true,1000,45000));
    assert(output.poll(1029)==F::NONE);assert(output.poll(1030)==F::LOOP_STALL);
    assert(!output.armed()&&output.tripped_at()==1030);checks++;
    output.heartbeat(1070);assert(!output.drive(true,1070,45000));
    output.drive(false,1071,45000);assert(output.fault()==F::LOOP_STALL);
    assert(output.clear(1072));assert(output.drive(true,1072,45000));
    assert(!output.clear(1073));checks++;
    output.heartbeat(1140);assert(output.fault()==F::LOOP_STALL&&!output.armed());checks++;
    OutputWatchdog stale;stale.heartbeat(10);assert(!stale.drive(true,70,45000));
    assert(stale.fault()==F::LOOP_STALL);checks++;
    OutputWatchdog stopped;stopped.heartbeat(0);assert(stopped.drive(true,0,1000));
    stopped.drive(false,10,1000);assert(stopped.poll(1000000)==F::NONE);checks++;
    OutputWatchdog deadline;deadline.heartbeat(0);assert(deadline.drive(true,0,1000));
    for(uint32_t now=10;now<1000;now+=10){deadline.heartbeat(now);assert(deadline.drive(true,now,120000));}
    deadline.heartbeat(1000);assert(deadline.fault()==F::MAX_ON&&!deadline.armed());checks++;
    OutputWatchdog wrap;wrap.heartbeat(0xfffffff0u);assert(wrap.drive(true,0xfffffff0u,1000));
    assert(wrap.poll(0x0du)==F::NONE);assert(wrap.poll(0x0eu)==F::LOOP_STALL);checks++;
    Sink s;Controller c(s);ready(c);assert(c.move_to(100,1000)==Result::OK);c.tick(1200);
    c.external_fault(Result::CONTROL_LOOP_STALL,1260);
    assert(s.safe()&&c.mode()==Mode::FAULT&&c.fault()==Result::CONTROL_LOOP_STALL&&!c.position_known());
    assert(c.move_to(100,1300)==Result::FAULT_ACTIVE);assert(c.clear_fault()==Result::OK);
    assert(c.move_to(100,1400)==Result::POSITION_UNKNOWN);checks++;
  }
  std::printf("PASS %u core scenarios (601 ramp stop phases, OTA, wizard, leases, CRC, override, lifecycle and independent output watchdog)\n", checks);
}
