// Acceptance probe, never a production roller controller. No networking/keys.
#include "driver/gpio.h"
#include "esp_ota_ops.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
void app_main(void) {
  gpio_set_level(GPIO_NUM_10,0);gpio_set_direction(GPIO_NUM_10,GPIO_MODE_OUTPUT);
  for(int pin=5;pin<=7;pin++){gpio_set_level(pin,0);gpio_set_direction(pin,GPIO_MODE_OUTPUT);}
  const esp_partition_t *slot=esp_ota_get_running_partition();esp_ota_img_states_t state;
  ESP_ERROR_CHECK(esp_ota_get_state_partition(slot,&state));
  ESP_LOGI("rollback_probe","TEST ONLY slot=%s offset=0x%lx pending_verify=%d outputs_disabled=1",slot->label,(unsigned long)slot->address,state==ESP_OTA_IMG_PENDING_VERIFY);
  // Deliberately never call esp_ota_mark_app_valid_cancel_rollback().
  vTaskDelay(pdMS_TO_TICKS(10000));
  ESP_LOGI("rollback_probe","Restarting without health confirmation");
  esp_restart();
}
