# Локальний API контролера

Локальна адреса — `http://<DHCP-IP>/taron`. HTTP Digest: admin і персональний web_password. Ресурси UI вбудовані; CDN та Інтернет для локального майстра не потрібні. Перше налаштування доступне на 192.168.4.1 у персональному AP через ту саму захищену сторінку. Старий /wifisave заблокований на всіх етапах: пароль Wi-Fi передається лише в тілі guarded POST, не в URL.

| Метод і шлях | Результат |
| --- | --- |
| GET /taron або / | Вбудована українська сторінка з Digest-входом, включно з першим boot |
| GET /taron/state | Поточний snapshot, boot_id, state_seq, config_revision, csrf, operations і capability активного локального сервісу |
| POST /taron/action | 202 із request_id; результат з'являється у state.operations |

Зміна: `Content-Type: application/x-www-form-urlencoded`, поле payload — JSON. Заголовок X-TarON-CSRF дорівнює csrf з поточного state. Якщо є Origin, він має точно відповідати HTTP/HTTPS Host цього контролера. Ліміт JSON 4096 байт, запиту 12500. POST не пише GPIO: передає операцію в чергу основного циклу. Максимум вісім локальних запитів; STOP очищує чергу й виставляє атомарний emergency_stop. 202 не означає завершення. Stock /cover/* повертає 403 use_guarded_api.

GET/POST /update повертає 403 use_guarded_native_ota, включно з активним setup AP. Єдиний канал оновлення — персонально автентифікований native OTA на 3232 з моторним update fence. Коди 202/403/405/413/429 виставляє наш обробник через native HTTP API, оскільки стандартний wrapper ESPHome 2026.10.2 відображає ці коди як 500.

У state доступні фактичні guard_loop_max_gap_ms/at_ms/work_ms/slowest_work та output_guard_started/samples/max_gap_ms/max_work_us/heartbeat_limit_ms. Основний цикл може затримуватися через SDK; IRAM ISR апаратного таймера перевіряє STBY кожні 5 мс і фіксує помилку після 30 мс без heartbeat або абсолютного max_on. Вона тільки вимикає вихід. Повторне ввімкнення до скидання заборонене; для clear_fault після такого спрацювання потрібна свіжа фізична присутність. Позиція стає unknown, опору треба встановити знову. Це програмна архітектура захисту; фізичну затримку вимкнення вимірюють на стенді.

| type локального payload | Додаткові поля / поведінка |
| --- | --- |
| stop | Негайний запит безпеки, переривання сервісу |
| open / close | Лише відома позиція й чинна калібровка |
| set_position | position_pct: ціле 0…100 |
| clear_fault | Тільки у спокої, не під час OTA |
| schedule_cache_local | enabled: true/false; збережений локальний дозвіл автономного розкладу, лише у спокої |
| config | expected_config_revision і config; CAS; reverse/підвищення дедлайну потребує фізичної присутності |
| wifi_config | ssid, password; у спокої, для вже налаштованого STA потрібна фізична присутність |
| service_begin | reference_only: false/true; перед цим обидві кнопки 3 с |
| lease | calibration_id, service_lease_id, seq — строго зростає |
| jog_start / jog_stop | calibration_id, service_lease_id; для start direction up/down |
| mark_closed / mark_open | calibration_id, service_lease_id; фактичну опору встановлює оператор |
| measure_open_start / measure_close_start | Ті самі capability, утримуваний вимір |
| measure_stop | Завершує вимір і додає sample |
| verify_target | Capability і position_pct — тільки наступний елемент 25,50,75,100,75,50,25,0 |
| verify_confirm | Capability, confirmed:true; тільки після всіх восьми перевірок |
| commit / abort | Capability; commit лише після підтвердження, abort повертає попередні часи |

Config дозволяє motor_max_on_ms 1000…120000, dead_time_ms 300…2000, jog_step_ms 100…1000, reverse_motor, swap_buttons, stop_on_link_loss, manual_override_minutes 0…1440, group_buttons, publish_interval_ms 500…5000. open_ms/close_ms змінює тільки повний майстер. Реверс анулює часи. Під час руху, сервісу чи OTA запис параметрів відхиляється.

Хмарний snapshot вилучає csrf, service_lease_id, physical_presence і локальний список operations. Сервісний capability повертається тільки власнику конкретного сервісного сеансу. Він не є паролем до решти пристроїв. Після boot усі локальні nonce/boot/session ID нові.

`state.schedule_cache` показує фактично збережений план, строк чинності, локальний дозвіл і журнал останньої спроби. Докладна поведінка та хмарні налаштування описані в [SCHEDULE_CACHE_UA.md](SCHEDULE_CACHE_UA.md).

Починаючи з 1.1.2, необов’язковий `state.network` містить знімок IP, маски, шлюзу, DNS, стану інтерфейсу й асоціації, RSSI/каналу та лічильники Wi-Fi disconnect/got-IP. Він оновлюється приблизно раз на хвилину тільки у спокої, поза сервісом та OTA; `sampled_at_ms` дозволяє побачити вік знімка. Наявність IP чи DNS у цьому об’єкті не доводить доступність шлюзу або успішне DNS-вирішення. Паролів у ньому немає.

## Сумісність і життєвий цикл

Config також приймає manual_override_min, group_button_events і state_publish_interval_ms з Word-ТЗ. Звітує обидві системи назв та open_duration_ms/close_duration_ms. Supervised boot health не рухає мотор: storage_verified та boot_healthy означають валідний NVS і 60 с guard loop; firmware_elf_sha256 ідентифікує конкретний образ. Під час setup AP рух заблокований; AP завершується через 10 хв. Усі входи OTA заблоковані update fence, а запити, прийняті до/під час OTA, залишаються rejected/updating після помилки, без відкладеного запуску. Для фізичних кнопок після OTA-помилки потрібне відпускання.
