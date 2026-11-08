#pragma once
#include "core.h"
#include <cstddef>

namespace taron::roller {
struct Record {
  uint32_t format{2}, revision{0}, open_ms{0}, close_ms{0};
  uint32_t max_on_ms{45000}, dead_time_ms{300}, jog_step_ms{300};
  uint32_t reverse_motor{0}, swap_buttons{0}, stop_on_link_loss{1};
  uint32_t manual_override_minutes{60}, group_buttons{0}, publish_interval_ms{500}, checksum{0};
};
static_assert(sizeof(Record) == 56, "Record must have no implicit padding");
inline uint32_t record_crc(const Record &v) {
  const auto *data = reinterpret_cast<const uint8_t *>(&v);
  uint32_t crc = 0xffffffffu;
  for (size_t i=0;i<offsetof(Record,checksum);i++) {
    crc ^= data[i];
    for (unsigned b=0;b<8;b++) crc=(crc>>1)^(0xedb88320u & (0u-(crc&1)));
  }
  return ~crc;
}
inline bool record_valid(const Record &r) {
  return r.format==2 && r.revision>0 && r.checksum==record_crc(r) &&
    r.max_on_ms>=1000 && r.max_on_ms<=120000 && r.dead_time_ms>=300 && r.dead_time_ms<=2000 &&
    r.jog_step_ms>=100 && r.jog_step_ms<=1000 && r.reverse_motor<=1 && r.swap_buttons<=1 &&
    r.stop_on_link_loss<=1 && r.group_buttons<=1 && r.manual_override_minutes<=1440 &&
    r.publish_interval_ms>=500 && r.publish_interval_ms<=5000 &&
    ((r.open_ms==0 && r.close_ms==0) || Calibration{r.open_ms,r.close_ms,r.revision}.valid(r.max_on_ms));
}
}  // namespace taron::roller
