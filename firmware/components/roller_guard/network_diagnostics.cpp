#include "roller_guard.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/wifi/wifi_component.h"
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_event.h>
#include <cstdio>

namespace esphome::roller_guard {
static std::string ip4_text(uint32_t value){
  const auto *b=reinterpret_cast<const uint8_t*>(&value);char text[16];
  snprintf(text,sizeof(text),"%u.%u.%u.%u",b[0],b[1],b[2],b[3]);return text;
}
void RollerGuard::network_event_(void *arg,esp_event_base_t base,int32_t id,void *data){
  auto *self=static_cast<RollerGuard*>(arg);
  // Event-loop callbacks must not log, allocate, write flash or touch motor state.
  if(base==WIFI_EVENT&&id==WIFI_EVENT_STA_DISCONNECTED&&data){
    const auto *event=static_cast<const wifi_event_sta_disconnected_t*>(data);
    self->wifi_last_reason_=event->reason;self->wifi_last_disconnect_at_=millis();self->wifi_disconnects_++;
  }
  if(base==IP_EVENT&&id==IP_EVENT_STA_GOT_IP)self->wifi_got_ip_++;
}
void RollerGuard::network_tick_(){
  if(!wifi_observer_)wifi_observer_=esp_event_handler_register(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&RollerGuard::network_event_,this)==ESP_OK;
  if(!ip_observer_)ip_observer_=esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,&RollerGuard::network_event_,this)==ESP_OK;
  const auto now=millis();
  if((network_diagnostics_at_?now-network_diagnostics_at_<60000:now<10000)||controller_.moving()||wizard_.active()||controller_.updating())return;
  network_diagnostics_at_=now;
  wifi_ap_record_t ap{};const auto associated=esp_wifi_sta_get_ap_info(&ap);
  auto *netif=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");esp_netif_ip_info_t ip{};
  const auto ip_result=netif?esp_netif_get_ip_info(netif,&ip):ESP_ERR_NOT_FOUND;
  std::string dns;
  if(netif){esp_netif_dns_info_t server{};if(esp_netif_get_dns_info(netif,ESP_NETIF_DNS_MAIN,&server)==ESP_OK&&server.ip.type==ESP_IPADDR_TYPE_V4)dns=ip4_text(server.ip.u_addr.ip4.addr);}
  auto body=json::build_json([&](JsonObject r){
    r["sampled_at_ms"]=now;r["framework_connected"]=wifi::global_wifi_component->is_connected();
    r["driver_associated"]=associated==ESP_OK;r["association_result"]=static_cast<int>(associated);
    r["interface_up"]=netif&&esp_netif_is_netif_up(netif);r["ip_result"]=static_cast<int>(ip_result);
    r["ip"]=ip4_text(ip.ip.addr);r["netmask"]=ip4_text(ip.netmask.addr);r["gateway"]=ip4_text(ip.gw.addr);r["dns"]=dns;
    if(associated==ESP_OK){r["rssi"]=ap.rssi;r["channel"]=ap.primary;}
    r["disconnect_count"]=wifi_disconnects_.load();r["last_disconnect_reason"]=wifi_last_reason_.load();
    r["last_disconnect_at_ms"]=wifi_last_disconnect_at_.load();r["got_ip_count"]=wifi_got_ip_.load();
  });
  network_diagnostics_.assign(body.c_str(),body.size());
  ESP_LOGW("taron-network","assoc=%d framework=%u ip=%s mask=%s gateway=%s dns=%s rssi=%d channel=%u disconnects=%u reason=%u got_ip=%u",
    associated,wifi::global_wifi_component->is_connected(),ip4_text(ip.ip.addr).c_str(),ip4_text(ip.netmask.addr).c_str(),
    ip4_text(ip.gw.addr).c_str(),dns.c_str(),ap.rssi,ap.primary,static_cast<unsigned>(wifi_disconnects_.load()),
    static_cast<unsigned>(wifi_last_reason_.load()),static_cast<unsigned>(wifi_got_ip_.load()));
}
void RollerGuard::network_state_(JsonObject r){
  if(!network_diagnostics_.empty())json::parse_json(network_diagnostics_,[&](JsonObject n){r["network"].set(n);return true;});
}
} // namespace esphome::roller_guard
