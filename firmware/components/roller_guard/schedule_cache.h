#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace taron::roller {
struct CachedRun {
  char id[40]{};
  uint32_t run_s{0},position{0},config_revision{0},end_s{0},grace_s{0};
};
struct ScheduleCache {
  uint32_t format{1},storage_revision{0},revision{0},issued_s{0},valid_until_s{0};
  uint32_t enabled{0},local_enabled{1},count{0},last_attempt_s{0};
  std::array<CachedRun,32> entries{};
  uint32_t checksum{0};
};
static_assert(sizeof(CachedRun)==60,"Stable NVS entry layout");
static_assert(sizeof(ScheduleCache)==1960,"Stable NVS cache layout");
inline uint32_t cache_crc(const ScheduleCache &v){
  uint32_t crc=0xffffffffu;auto *b=reinterpret_cast<const uint8_t*>(&v);
  for(size_t i=0;i<offsetof(ScheduleCache,checksum);i++){
    crc^=b[i];for(unsigned n=0;n<8;n++)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1)));
  }return ~crc;
}
inline bool cache_plan_valid(const ScheduleCache &v){
  if(v.format!=1||v.enabled>1||v.local_enabled>1||v.count>32)return false;
  if(!v.revision)return !v.enabled&&!v.count;
  if(v.issued_s<1700000000u||v.valid_until_s<=v.issued_s||v.valid_until_s-v.issued_s>86400u)return false;
  uint32_t previous=0;
  for(unsigned i=0;i<v.count;i++){
    const auto &e=v.entries[i];
    if(e.id[36]!=0||std::strlen(e.id)!=36||e.position>100||!e.config_revision||e.grace_s>120||
       e.run_s+120<v.issued_s||e.run_s<=previous||e.end_s<=e.run_s||e.end_s>=v.valid_until_s||
       e.end_s-e.run_s>240||e.grace_s>=e.end_s-e.run_s)return false;
    for(unsigned k=0;k<36;k++){
      const char ch=e.id[k];
      if(k==8||k==13||k==18||k==23){if(ch!='-')return false;}
      else if(!((ch>='0'&&ch<='9')||(ch>='a'&&ch<='f')))return false;
    }
    for(unsigned k=0;k<i;k++)if(std::strcmp(v.entries[k].id,e.id)==0)return false;
    previous=e.run_s;
  }return true;
}
inline bool cache_record_valid(const ScheduleCache &v){
  // Bound the UUID string before any strlen on potentially damaged flash.
  for(const auto &e:v.entries)if(e.id[36]!=0)return false;
  return v.storage_revision&&v.checksum==cache_crc(v)&&cache_plan_valid(v);
}
inline int cache_due(const ScheduleCache &v,uint32_t utc){
  for(unsigned i=0;i<v.count;i++)if(v.entries[i].run_s>v.last_attempt_s&&v.entries[i].run_s<=utc)return static_cast<int>(i);
  return -1;
}
inline const char *cache_skip_reason(const ScheduleCache &v,const CachedRun &e,uint32_t utc,
 bool clock,bool boot,bool busy,bool manual,uint32_t config){
  if(!clock)return "clock_unsynced";
  if(!v.enabled||!v.local_enabled)return "cache_disabled";
  if(utc>=v.valid_until_s)return "cache_expired";
  if(utc<e.run_s||utc-e.run_s>e.grace_s)return "cache_misfire";
  if(!boot)return "boot_not_healthy";
  if(busy)return "busy";
  if(manual)return "manual_override";
  if(config!=e.config_revision)return "config_revision_mismatch";
  return "";
}
} // namespace taron::roller
