# Каталог HTTP API TarON roller blinds

Повні схеми, помилки, заголовки, CAS та приклади типів — у openapi.yaml. Базовий URL: https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1

| Метод | Шлях | Призначення | Доступ |
| --- | --- | --- | --- |
| GET | `/blinds` | Три ролети, свіжість і останні команди | Власник або scoped bot |
| GET | `/blinds/{device_id}` | Одна ролета й ETag реєстру | Власник або scoped bot |
| PATCH | `/blinds/{device_id}` | Назва, кімната, дозвіл керування | Власник |
| POST | `/blinds/{device_id}/commands` | Відкрити, закрити, позиція, стоп та власницький сервіс | Власник або scoped bot |
| GET | `/blind-commands/{id}` | Команда та історія ack | Власник або scoped bot |
| GET | `/blind-commands` | Журнал команд із cursor | Власник або scoped bot |
| POST | `/blind-commands/{id}/cancel` | Скасувати тільки queued команду | Власник |
| GET | `/blinds/{device_id}/config` | Desired і reported, окремі ревізії | Власник |
| PATCH | `/blinds/{device_id}/config` | Застосувати конфігурацію з CAS | Власник |
| GET | `/blind-operations/{id}` | Результат запису конфігурації або сервісного кроку | Власник |
| POST | `/blinds/{device_id}/calibration-sessions` | Створити сеанс після фізичного підтвердження | Власник |
| GET | `/blind-calibration-sessions/{id}` | Сеанс, виміри і крок перевірки | Власник |
| DELETE | `/blind-calibration-sessions/{id}` | Запросити stop і завершення сеансу | Власник |
| POST | `/blind-calibration-sessions/{id}/actions` | Крок майстра або renewal | Власник |
| GET | `/blind-groups` | Групи та політика живлення | Власник або scoped bot |
| POST | `/blind-groups` | Створити групу | Власник |
| PATCH | `/blind-groups/{id}` | Змінити групу | Власник |
| DELETE | `/blind-groups/{id}` | Видалити вільну групу | Власник |
| POST | `/blind-groups/{id}/commands` | Груповий запуск або незалежний stop усіх | Власник або scoped bot |
| GET | `/blind-group-commands/{id}` | Результат кожного учасника | Власник або scoped bot |
| GET | `/blind-schedules` | Правила й наступні запуски | Власник |
| POST | `/blind-schedules` | Створити правило | Власник |
| GET | `/blind-schedules/{id}` | Правило з ETag | Власник |
| PATCH | `/blind-schedules/{id}` | Змінити правило й перерахувати запуск | Власник |
| DELETE | `/blind-schedules/{id}` | Видалити майбутні запуски | Власник |
| POST | `/blind-schedules/preview` | 14 запусків без фізичної дії | Власник |
| GET | `/blinds/{device_id}/events` | Журнал подій ролети | Власник або scoped bot |
| PUT | `/blinds/{device_id}/override` | Ручна пауза 0–1440 хвилин | Власник або scoped bot |
| DELETE | `/blinds/{device_id}/override` | Зняти паузу без запуску пропущеного | Власник або scoped bot |
| GET | `/blinds/system/health` | WebSocket, планувальник і живлення | Власник |
| GET | `/blinds/sun-times` | Сонце для координат будинку | Власник |
| GET | `/blinds/system/settings` | Налаштування будинку | Власник |
| PATCH | `/blinds/system/settings` | Координати, IANA timezone і перевірка живлення | Власник |
| GET | `/blinds/system/schedule-cache` | Стан автономного кешу й підтвердження плат | Власник |
| PATCH | `/blinds/system/schedule-cache` | Увімкнення, горизонт і допуск автономного кешу | Власник |
| GET | `/blinds/system/events` | Загальний журнал, включно з розкладами | Власник або scoped bot |
| GET | `/bridge/connect` | Додатковий WebSocket MQTT-мосту | Bridge token |
| GET | `/blind-devices/connect` | Прямий захищений WebSocket контролера | Власний device token |
