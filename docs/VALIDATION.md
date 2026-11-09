# Докази перевірки програмної частини

Дата: 2026-11-09. blind-01 перевірена як справжня USB-плата без драйвера, мотора та кнопок. Власник ще очікує частину деталей; моторне приймання не виконано. Докладні факти та SHA-256 — у HARDWARE_VALIDATION_UA.md і hardware-commissioning.json.

| Перевірка | Результат та межа |
| --- | --- |
| Production builds | 3/3 повні ESP32-C3 compile/link, ESPHome 2026.10.2 / ESP-IDF 5.5.6 / esp_websocket_client 1.6.1; персональні factory/OTA/ELF/partition images |
| Розмір | App 1 202 544 байт; 65.5% OTA-слота 1 835 008 байт, запас 34.5%. Це статичний розмір, не вимір пікового runtime heap |
| Реальне C++ ядро | 720 host scenarios з assert: 601 фаза STOP, deadline/reverse/OTA, повний майстер, CRC/rollover/override; незалежний output watchdog, незнімний повторним write fault, unknown після аварії |
| Протокол JS | 10/10 тестів; retained, boot/TTL/types/revision, duplicate/conflict/cache, 150 renewals і renewal після STOP |
| API | 59/59 тестів, у тому числі 47 blinds і 12 наявних; auth/CORS, CAS, idempotency, ACK retry, epochs, groups, scheduler/DST/conflicts, telemetry/retention, event pagination, peer close |
| Telegram ролет | 27/27 тестів бота, включно з 7 ролет: user/chat/expiry/one-use, scoped identity, actual terminal status, private AI schema, menu і 101 equal-time events без втрат |
| Дашборд | Syntax check всіх скриптів, 11/11 UI/proxy/release тестів; новий модуль перевірено також у браузері |
| Контракти | OpenAPI 3.1 та AsyncAPI 3.0 валідні через swagger-parser 12.1.0 та @asyncapi/parser 3.6.6 |
| Local integration | Реальні workerd/Durable Object/D1 + три імітовані WSS-клієнти: auth, hello, state, command/ack, duplicate один рух, sequential group/journal |
| Production smoke до підключення плати | 401 без auth, 403 сторонньому origin, 403 бот-токену на settings, scoped reads, три персональні WSS handshakes без підміни facts; цей історичний smoke повторно проти підключеної плати не запускати |
| Справжня blind-01 | USB запис/readback, чисте NVS, guarded onboarding у TP-Link_BDA8, WSS/TLS online, справжній STOP/terminal ack та idempotency, точний ELF і OTA з новим здоровим boot |
| Локальна безпека | Digest 401, CSRF 403, method 405; /update, /cover/* та /wifisave 403; service без physical presence й open без калібровки відхилені; POST 202 і результат операції підтверджені |
| Інсталятор | Правильний пакет прийнятий; зіпсований файл, інший chip header із перерахованим checksum та чужий device manifest відхилені до апаратних операцій; погані образи не передавалися платі |
| Production дані | blind-01 передає власні справжні факти; blind-02/03 не підключалися, offline/boot null. Позиція всіх unknown, калібровки не вигадувалися |

## Браузерна перевірка

Локальний дашборд із справжнім backend і імітаторами: вхід власника, 3 картки, завершення open після ack, solar +20, 14-preview і збереження, офлайн-блокування, відмова сервісу офлайн. Знайдене накладання CSS на hidden виправлено. Перевірено DOM/інтеракції; інструмент screenshot повертав помилку, тому доказу візуального рендеру різних екранів немає. Сервісний майстер на реальному моторі не запускали.

## Існуючі сторонні тести

Повний bot suite тепер проходить 27/27. Виправлено порядок маршрутизації останнього зовнішнього вимірювання, узгоджено mock-схему зі справжніми відповідями D1 і відновлено перевірку фактичних SQL-відповідей. Збережено виправлення добових екстремумів і компактний голосовий інтерфейс із чату Dashboard. Релізні перевірки запускаються також перед кожним Wrangler deploy.

## Особливість цього Windows

workerd persistence й власний host executable у Documents зіткнулися з runtime readonly/timeout. Ті самі тести успішно виконані в коротких каталогах C:/taron-build/cloud-test-final і C:/taron-build/host-tests. Node SQLite підтвердив доступність схеми. Це не production-помилка Cloudflare. Для повторення задайте TARON_TEST_ROOT і короткий persist-to.

## Межі результату

USB flash, реальні мережа/ACK/OTA, відновлення після пошкодженого завантаження і контрольований bootloader rollback першої плати перевірені. Ще немає осцилограми GPIO і виміряного STOP ≤100 мс, brownout/NVS power-cut, точності полотна ±5 п.п., 20 циклів, 24 год чи підтвердження 12 В / 1 А. blind-02/03 мають лише перевірені образи. Статус кожного пункту — у SPEC_AUDIT.md.

Boot-health/provisioning/OTA fence/release і OutputWatchdog виконуються спільним C++ кодом у host та firmware. Увімкнено SDK rollback і два слоти, вимкнені ранні стандартні підтвердження. Реальна OTA blind-01 підтвердила новий boot, точний 64-символьний ELF, NVS та 60 с здорового циклу. Окремий справжній тестовий образ залишився pending_verify і перезапустився: bootloader повернув робочу 1.1.2. Після тесту неактивний слот відновлений правильною 1.1.2; пробний образ не входить до установчих образів. Докази — у hardware-commissioning.json.

SDK debug headers відсічені CONFIG_LOG_DEFAULT_LEVEL=1/CONFIG_LOG_MAXIMUM_LEVEL=1; production logger WARN. Exact-value audit охоплює джерела, контракти, UI, build і sanitized UART logs; витоків ключів не знайдено. Перевірка домашнього Wi-Fi пароля виконана до видалення тимчасового експорту профілю Windows; цей експорт у пакеті відсутній. Published JS/CSS ролет побайтово збігаються з перевіреними файлами; версії — у deployment-report.json.

Під час підключення SDK реально затримував основний цикл приблизно на 2.3 с. Незалежний короткий IRAM ISR таймера перевіряє вихід кожні 5 мс; після 30 мс без heartbeat вимикає STBY і фіксує fault. Він не запускає мотор і не виконує мережу/JSON/flash. Runtime counters показують її роботу під час цієї затримки; це не осцилограма вимкнення фізичного драйвера.


## Автономний кеш і фактична мережа

Додано 20 host-перевірок кешу й heartbeat після спокійного flash-запису; загалом 720 сценаріїв. API має 59 тестів; контракти — 38 HTTP операцій. Реальні cache/local-permission тести прив’язані до точного ELF у hardware-commissioning.json. Візуально перевірено вікно налаштувань кешу через локальний стенд із тією самою production JS/CSS та справжнім API лише для читання. Production-вхід власника не обходився. Локальний HTML звіряється після нормалізації CRLF, яку виконує компілятор C++ для raw string.

2026-11-09 зафіксовано втрату Wi-Fi при підключеному USB; журнал показав повторні connection timeout. Після USB reset без зміни прошивки чи облікових даних зв’язок відновився. Це не є успішним довготривалим мережевим прийманням. Деталі й поточні спостереження включено до апаратного звіту.
