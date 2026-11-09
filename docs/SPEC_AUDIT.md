# Аудит виконання TARON RB FW 001

Стан на 2026-11-09: програмна частина реалізована, Cloudflare API/бот/дашборд розгорнуті. blind-01 підключена лише через USB: перевірено справжні flash, Wi-Fi, WSS і OTA; образи оновлено до 1.1.2. Деталі для моторного стенду власник ще очікує. 720 host-сценаріїв не є фізичними випробуваннями встановленого приводу. Факти першої плати й межі перевірки наведені в HARDWARE_VALIDATION_UA.md.

Основний транспорт змінено власником на прямий WSS без домашнього хоста. Транспортні пункти оригінального Word-ТЗ читати разом з ARCHITECTURE_AMENDMENT_UA.md; safety, ack, dedup, scheduler та права не послаблено. Початковий audit з незавершеним кодом збережений в archive і більше не є поточним статусом.

| ID | Вимога | Реалізація / доказ | Що ще перевірити |
| --- | --- | --- | --- |
| T01 | Boot/reset/watchdog без руху | Boot unknown і safe_outputs у ядрі; blind-01 реально прошита та перезапущена, новий boot_id/unknown підтверджені LAN і Cloudflare | Виміряти GPIO/STBY на реальній платі до і під час reset/watchdog |
| T02 | STOP до 100 мс, усі фази рампи | 601 host фаза STOP, жоден старий tick не відновлює виходи | Осцилографом підтвердити час вимкнення фізичних виходів |
| T03 | STOP при jog і калібруванні | Core/wizard припиняють рух, lease анулюється, попередні часи повертаються | Пройти майстер із мотором і натиснути STOP на кожній стадії |
| T04 | Кнопки, напрямки, реверс | Один автомат для кнопок/UI/WSS; dead time, debounce, swap/reverse; reverse анулює часи | Перевірити полярність, дебаунс і кожну фізичну кнопку |
| T05 | Обидві кнопки | STOP, 3 с presence, 8 с керований AP при offline | Виміряти реальні натискання та відсутність старту при відпусканні |
| T06 | Завислий UI і абсолютний дедлайн | Tick/deadline, renewal без подовження; незалежний IRAM ISR output watchdog 5 мс, heartbeat 30 мс, незнімний повторним write fault; 720 host scenarios і реальні runtime counters | На моторі підтвердити вимкнення STBY під час зупинки основного циклу й навантаження мережі |
| T07 | Втрата service lease до 750 мс | Окремий lease, seq, ненульовий capability; core/HTTP тести | Обірвати реальну сесію, виміряти STOP |
| T08 | Втрата Wi-Fi/транспорту | Hooks link_loss, stop_on_link_loss, WSS receipt/welcome watchdog, reconnect | Вимкнути AP/WAN у русі, потім перевірити reconnect без повтору |
| T09 | Black hole і brownout | Тайм-аути й boot unknown реалізовані | Фізичний black hole та контрольоване просідання живлення |
| T10 | Повний майстер і запис | 6 вимірів, медіани, розкид, 8 цілей, явний commit; core PASS, target build | Виконати на кожній ролеті з фізичним підтвердженням |
| T11 | Power cut під час commit | Два банки NVS, CRC32, revision і readback; усі байти Record corruption перевірені | Вимикання живлення на фазах запису й перевірка відновлення |
| T12 | Unknown після boot | Core PASS; на blind-01 реальні reset/OTA з новим boot_id та position null/unknown; reference-only реалізований | Встановлення опори на моторі без повного перекалібрування |
| T13 | Точність 0/25/50/75/100 | Алгоритм і двонапрямна послідовність реалізовані; не видаються за вимір | Виміряти фактичну похибку ≤5 п.п. в обох напрямках |
| T14 | 20 повних циклів | Лічильний тест не підміняє ресурсний стенд | 20 фізичних циклів кожної ролети з оглядом механіки/нагріву |
| T15 | Дубль не повторює рух | JS ledger, нативний адаптер і actual workerd із клієнтом: один рух для одного ID | Повтор того самого пакета реальній ESP32; основний канал WSS замість MQTT |
| T16 | Конфлікт command_id | Canonical hash conflict, 409 і відхилення зміненого payload; PASS | Наскрізно підтвердити на реальній платі без другого руху |
| T17 | Boot/TTL/replay | Строгі UUID/home/device/boot/revision/UTC, без офлайн replay; PASS та target build | Reset/reconnect реального пристрою зі старими пакетами |
| T18 | Невалідний UTC | SNTP freshness/clock jump перевірка, UTC gate; JS/API тести | Прибрати SNTP і перевірити clock_invalid без втрати STOP |
| T19 | MQTT ACL або погоджений WSS scope | Окремі device hashes, wrong-device unit reject, 3 production auth handshakes; blind-01 реально працює через перевірений TLS/WSS із власними facts/ack | Broker ACL не є залежністю цього випуску; MQTT опціонально не атестований |
| T20 | Авторизація API | Owner session, scoped bot/device, CORS/trust-header overwrite; unit і production 401/403 PASS | Програмна перевірка виконана; власницький UI перевірено локально |
| T21 | HTTP idempotency | 24 год, однаковий ID/відповідь, changed payload 409; unit/workerd та справжня STOP-команда до blind-01 з terminal ack | Програмна перевірка виконана; механічний повтор руху перевіряється після монтажу |
| T22 | ETag конфігурацій | CAS metadata/config/group/schedule, desired/applied revisions, operation до config/reported; unit PASS | Перевірити запис реальної NVS окремо за T11 |
| T23 | Втрата ack | Один повтор незмінного пакета, не повторний ID; потім outcome_unknown; unit PASS | Втрата ack між фізичною платою й хмарою |
| T24 | Reconnect та epoch | DO epoch, client connection-generation fence, fresh state gate, peer close; unit/workerd PASS | Мережеві перепідключення реального ESP32 |
| T25 | Часткова відмова групи | Sequential snapshot children і видимі partial_failure, TTL при dispatch; unit/workerd PASS | Фізична група, один контролер offline/fault |
| T26 | Груповий STOP | Queued children скасовано, незалежний STOP кожному; unit PASS | Зупинка під час реального послідовного запуску |
| T27 | Master кнопка без циклу | Джерело виключене, очікування його мотора, event ID dedup; stale/offline події не виконуються; unit PASS | Кнопка на реальному master та повтор/reconnect тієї самої події |
| T28 | Sunset ± offset | SunCalc 1.9.0, ті самі occurrence/preview, −/+20 хв; unit і browser PASS | Програмна перевірка виконана; фізичний пробний розклад після монтажу |
| T29 | DST і північ | Kyiv missing/repeat, solar anchor crossing midnight; unit PASS | Програмна перевірка виконана |
| T30 | Повтор alarm | DO/D1 occurrence reservation, deterministic ID; unit PASS | Програмна перевірка виконана |
| T31 | Немає даних сонця | LOCATION_REQUIRED/NO_VALID_OCCURRENCE, немає вигаданих координат; unit PASS, реальні coords імпортовано | Програмна перевірка виконана |
| T32 | Override і конфлікт правил | Monotonic local priority, fenced cloud clear, deterministic collision; core/API PASS | Фізичне натискання під час реального розкладу |
| T33 | Telegram callback права | 7 тестів: user/chat/expiry/one-use/scope/result і event pages; menu зареєстроване production cron | Перевірити власні кнопки з підключеними приводами |
| T34 | Закриття UI у майстрі | pointerup/cancel/blur/pagehide припиняють lease, на платі 750 мс deadline; core PASS | Закрити реальний браузер/мережу під час утримання на стенді |
| T35 | OTA і пошкоджений образ | Реальні USB/OTA/reboot blind-01, відхилення пошкодженого образу й автоматичне відновлення; контрольований pending_verify boot і bootloader rollback на точний робочий ELF 1.1.2; Wi-Fi/NVS збережені, обидва слоти відновлені; /update 403, native OTA автентифікований | Відмова OTA під час підключеного приводу й повтор на blind-02/03 |
| T36 | 24 години | Heartbeat/diagnostics/retention реалізовані | 24-годинний безперервний фізичний прогін, без імітації результату |
| T37 | Живлення трьох приводів | Хмарний бюджет 1, sequential, parallel лише після підтвердження | Виміряти пуск/роботу 12 В / 1 А; підібрати живлення за фактичними струмами |
| T38 | Приватність | Різні ключі, SHA у D1, без токенів URL/state/AI; exact-value audit джерел, build і UART логів; Wi-Fi через guarded POST, пароль у чат не виводився | Перевірити майбутні польові логи після монтажу; приватний пакет не публікувати |
| T39 | Навантаження і flash | Bounded queues/ledger, coalescing, 500 мс moving, 30 с idle, telemetry 60 с, NVS тільки commit; host/API PASS | Runtime heap/Wi-Fi навантаження та кількість записів на ESP32 |
| T40 | Наскрізна затримка | Справжній Cloudflare → ESP32 → terminal STOP ack, HTTP повтор та 409 conflict; час програмного round trip записаний окремо | Виміряти WAN command-to-output/STOP на реальних приводах; ACK round trip не є часом GPIO |
| T41 | Понад 128 renewals | 150 HTTP renewals, core/JS PASS, command history не росте, абсолютний deadline не змінюється | 30 с реального hold/renew каналу на стенді |
| T42 | Renewal після STOP | Lease invalidation і seq gate, core/JS PASS | Після реального STOP надіслати запізнілі renewal без нового руху |

## Наступний фізичний крок

blind-01 уже позначена за MAC 7C:E8:B1:D1:78:7C і працює через USB; її не потрібно повторно прошивати для монтажу. Після отримання деталей від’єднати USB, перевірити вихід Mini360 3.3 В мультиметром, зібрати авторську низьковольтну схему, виміряти GPIO/STBY без механіки, пройти майстер і стендові пункти послідовно. Для blind-02/03 використати їхні окремі образи й повторити приймання. Не вважати «прошити і ввімкнути в розетку» завершеним прийманням.

Для фактичного закриття рядка записати дату, плату/образ SHA-256, виміряний результат і умови; при відмові виправити й повторити. Без енкодера/струмового датчика ПЗ не може гарантувати точність, кінець ходу чи визначення перешкоди без цих вимірів.

Повні команди, схема, контрольні дії, OTA та recovery: INSTALLATION_UA.md. Усі HTTP маршрути: API_CATALOG_UA.md і openapi.yaml; WebSocket/MQTT: asyncapi.yaml.


## Розширення P2: автономний кеш

Додано прошивку, owner API, Durable Object журнал володіння, налаштування обох вебінтерфейсів, стан у Telegram та довідник AI. Перевірки: 720 host-сценаріїв, 59 API-тестів і окремі реальні звіти schedule_cache/cache_local_permission у hardware-commissioning.json. Фізичні критерії P0/P1 залишаються: рух під навантаженням, похибка, WAN-loss під рухом, струм, цикли й тривалість потребують приводу. Інші P2-покращення є окремими роботами.
