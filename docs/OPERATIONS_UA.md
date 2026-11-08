# Cloudflare · експлуатація та відновлення

Основний шлях: ESP32-C3 → WSS/TLS:443 → smart-home-api-v2 → один Durable Object на home-main; D1 зберігає audit, фактичний стан, конфігурації, команди й розклади. Хост MQTT/міст не потрібен. Опціональні MQTT/bridge інтерфейси не використовуються в цій установці.

## Розгорнуті версії

| Компонент | Version ID |
| --- | --- |
| smart-home-api-v2 | 2d88b664-b126-459c-acfa-f6acd6895fe7 |
| home-monitor-bot | 5c8e1841-686c-40c4-889e-dd4938e3cce5 |
| home-monitor-dashboard | cc0db8b0-3caf-4999-9d80-a5100f294335 |

API: https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1

Дашборд: https://home-monitor-dashboard.mykola-taran-88.workers.dev

Версії перевірено 2026-11-08 через Cloudflare API; bot/dashboard розгорнуті 7 листопада, API уточнено 8 листопада. Перед змінами збережено Worker source/settings/deployments у private/cloudflare-before-blinds. Поточний snapshot може включати персональні дані конфігурації, тому до загального пакета не входить. Наявні voice/кліматичні функції збережено.

## Міграції й налаштування

До спільної бази додані тільки migrations/0008_roller_blinds.sql і 0009_blinds_telegram.sql. Старі сторонні міграції автоматично не застосовувалися. Вставлено три principals із SHA-256, raw device token живе на відповідній платі. Settings будинку взято з наявних latitude/longitude/timezone; power_parallel_verified=0. Фіктивних device facts у production немає.

BLINDS_BOT_TOKEN_HASH встановлено як secret API; BLINDS_API_TOKEN — secret бота. У браузер вони не потрапляють. Bot binding BLINDS_API звертається до Worker; доступ обмежений приватним owner bot_users або явним BLINDS_TELEGRAM_USER_IDS. Telegram не має доступу до моторних налаштувань і сервісних capability.

API cron щохвилини ремонтує alarms координатора; чинний 5-хвилинний weather job збережений. Bot cron щохвилини відновлює очікування ack, обробляє notices і реєструє /blinds без видалення наявних команд. Старий 5-хвилинний agent збережений. Одноразові callback зберігаються server-side, строк 5 хвилин; HTTP idempotency — 24 години. Усі довірені actor/home headers зовнішнього запиту перезаписуються.

## Семантика команд

HTTP 202 ≠ мотор рушив. command_id незмінний при повторі; accepted/started/completed — окремі ack, ack_seq монотонний для boot. Втрата ack дає один повтор того самого payload через 3 с; потім outcome_unknown, а не фальшивий успіх. Групи резервують живлення й починають TTL дочірньої команди при її dispatch. Невизначений старий рух утримує бюджет до жорсткого дедлайну. STOP має окремий пріоритет.

При reconnect потрібні hello, новий epoch і свіжий state. Старе з'єднання й старі факти не можуть керувати новим boot. Відновлюються факти й ack; черга офлайн-напрямків не програється. При заміні/відкликанні principal активне з'єднання закривається не пізніше чергової хвилинної перевірки. Нова фізична дія блокує старий cloud clear override через observed_manual_event_id.

## Діагностика й строки

GET /blinds/system/health власника: зв'язки, вік last_seen, boot/revision, scheduler/alarm, погодинний min/max heap, min RSSI та uptime за останню добу. Діагностика не рухає мотор. telemetry агрегується погодинно, лише для актуального boot.

- Команди/ack і події: 90 діб; видаляються лише завершені команди.
- Config audit та завершені operation: 365 діб.
- Погодинна діагностика: 30 діб.
- HTTP idempotency та frame receipts: 24 години.
- Bot processed-event dedup: 7 діб; повторні notices однакового виду приглушуються на 5 хв.

Очищення обмежене партіями, активні команди/сесії не видаляються. Event cursor бота йде від старих до нових з composite timestamp+id, тому 100+ подій однієї мілісекунди не губляться.

## Резервне відновлення

Перед міграціями отримано Cloudflare D1 Time Travel bookmark у private/DB-before-blinds-restore-point.json. SQL export повертав Cloudflare authentication error 10000; це не повний SQL backup. SELECT, DDL, secrets і deploy дозволені та виконані; Time Travel є збереженою точкою відновлення керованої бази.

Повернути окремий Worker можна через wrangler rollback його попереднього version_id з приватного deployments snapshot, після перевірки сумісності. Старий API не використовує additive blind_* таблиці, їх не потрібно видаляти для відкату. При появі хмарної проблеми спочатку не запускати нові напрямкові команди, перевірити фактичний стан локально.

**Відновлення спільної D1 на bookmark поверне також кліматичні/енергетичні дані до того часу.** Це не автоматична recovery-дія пакета. Потрібно спочатку зберегти актуальні дані й усвідомлено обрати час; не застосовувати Time Travel лише для відкату інтерфейсу.

## Відтворення deployment

З кожного відповідного репозиторію wrangler deploy --dry-run, потім deploy: спочатку API, далі бот, далі dashboard. Використовувати ті самі D1/bindings і не замінювати існуючі secrets. tools/configure-cloud-secrets.mjs передає scoped credentials через stdin, без виводу значень. tools/snapshot-cloudflare.mjs — read-only snapshot чинних Worker; не перезаписує збережений перед blinds стан. tools/smoke-production.mjs перевіряє scoped reads та WSS auth без hello/state/руху; запускати лише до встановлення плат, бо він замінює їх socket epoch і очікує unknown/offline.

Оригінальне Word-ТЗ має SHA-256 28443505a861847a98b43f591170c9c2a6d177583f32d42cb1918844f03fd8d5. Для випуску його транспортні пункти читаються разом з ARCHITECTURE_AMENDMENT_UA.md. OpenAPI містить 36 операцій: 32 з ТЗ та 4 доповнення прямої WSS/системної інтеграції.

## Уточнення завершального аудиту 2026-11-08

Config API приймає назви з Word-ТЗ (manual_override_min, group_button_events, state_publish_interval_ms), зберігаючи внутрішні сумісні aliases; конфлікт дубльованих значень відхиляється. Відповіді помилок містять code, український message, details і retryable. Guided-сервіс приймає mode та operator_present, без обходу фізичного підтвердження.

Command retry прив’язаний до epoch сокета, на який пішов перший dispatch. Після reconnect старий напрямок не пересилається навіть у межах TTL; результат TRANSPORT_RECONNECTED/outcome_unknown. STOP зберігає окремий пріоритет. Hello потрібний протягом 5 с; unready socket закривається окремим alarm. Відоме закриття сокета негайно дає offline, без вигаданого stopped.

Health містить добові server-observed command_accept_latency_ms, command_start_latency_ms, command_completion_ms, scheduler_lag_ms, duplicate_rejected_count, expired_rejected_count, fault_count і device_wss_reconnect_count. Сирий stop_output_latency_ms лишається null до фізичного виміру; mqtt_reconnect_count null, бо цей транспорт не налаштований. Часові метрики рахуються лише з серверного UTC, не з ESP uptime. Метрики очищаються за 30 діб; KV cleanup проходить наступні сторінки, навіть коли перші 1000 ключів ще свіжі.

У firmware введено boot health gate: первинний валідний NVS запис, 60 с регулярного guard loop без руху, коректні rollback SDK flags і два OTA слоти. OTA tool звіряє новий boot, firmware ELF SHA-256 і healthy/storage flags. Реальну працездатність rollback ще не атестовано на платі.
