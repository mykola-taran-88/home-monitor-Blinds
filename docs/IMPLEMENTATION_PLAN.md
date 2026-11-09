# Етапи TarON roller blinds · стан 2026-11-09

| Етап | Виконаний результат | Залишок |
| --- | --- | --- |
| 1. Основа і контракти | Окремий компонент, три профілі, атрибуція, OpenAPI/AsyncAPI, персональні секрети | Немає програмного залишку |
| 2. Прошивка | Guarded core, незалежний output watchdog, кнопки, deadline/lease, два NVS банки, локальний майстер/reference-only, OTA lock; три C3 build 1.1.2 і 720 host scenarios | Реальні GPIO/STOP, NVS power cut, точність і цикли з мотором |
| 3. Транспорт | WSS/TLS із CA, epochs, receipt/reconnect, boot/TTL/dedup, пріоритет STOP; blind-01 реально online з terminal ack | Мережеві відмови під час фізичного руху; брокер за погодженою зміною не потрібний |
| 4. Cloudflare API | D1/DO, усі маршрути, auth/CAS/idempotency, operation/ack/state/event, retention/cron; справжні факти й STOP blind-01 | Перевірки з установленими приводами та рештою контролерів |
| 5. Інтерфейси | Дашборд і власницький Telegram, групи, STOP, override, сервісний UI | Операторська перевірка справжніх приводів |
| 6. Розклади | SunCalc 1.9.0, offset, 14-preview, DST/midnight, dedup occurrence, misfire, conflicts, manual priority; автономний NVS-кеш до 24 год, owner API та налаштування обох вебінтерфейсів | Пробний запуск з реальною ролетою |
| 7. Випуск | Production deployment, три персональні factory/OTA, manifest/SHA, пакет і tools; blind-01 реально пройшла USB/Wi-Fi/WSS/OTA | Тривала перевірка Wi-Fi; монтаж після отримання деталей, blind-02/03, калібрування, 20 циклів/24 год і живлення |

Наявні сторонні незакомічені зміни API/голосового помічника збережено. Перед deployment знято приватний snapshot чинних Worker source/settings/deployments; live бот і дашборд вже містили голосові функції. Їх не видаляли.

Git root батьківського каталогу — C:/Users/Taran_A. Компоненти є окремими репозиторіями; не виконувати загальний git add/commit у корені workspace. У private лежать паролі й матеріали відновлення, у Git вони не входять.

Початкові незавершені audit/plan/validation збережено у docs/archive. Вони історичні й не описують випуск.
