# TarON · три ролети

Програмна реалізація TARON RB FW 001 з погодженим прямим ESP32 → WSS/TLS → Cloudflare. API, Durable Object, Telegram і дашборд розгорнуто 7–8 листопада 2026. Три персональні ESP32-C3 factory/OTA образи зібрано. Монтаж, калібрування й приймання реальних моторів ще потрібні.

- [Установлення, схема, калібрування, OTA та відновлення](docs/INSTALLATION_UA.md).
- [Аудит 42 перевірок ТЗ](docs/SPEC_AUDIT.md) і [програмні перевірки](docs/VALIDATION.md).
- [Зміна архітектури](docs/ARCHITECTURE_AMENDMENT_UA.md), [етапи](docs/IMPLEMENTATION_PLAN.md).
- [OpenAPI](docs/openapi.yaml), [AsyncAPI](docs/asyncapi.yaml), [локальний API](docs/LOCAL_API_UA.md).
- [Cloudflare: експлуатація та відновлення](docs/OPERATIONS_UA.md).
- [Автономний кеш розкладів](docs/SCHEDULE_CACHE_UA.md) і [мережева діагностика](docs/NETWORK_DIAGNOSTICS_UA.md).
- [Паралельні групи з окремими блоками живлення](docs/PARALLEL_GROUPS_UA.md).

[Дашборд](https://home-monitor-dashboard.mykola-taran-88.workers.dev): вкладка «Ролети», наявний вхід власника. У приватному чаті наявного бота — `/blinds`. Виконання підтверджує контролер; HTTP 202 лише приймає запит. Після boot положення невідоме до фізичної опорної точки.

`python tools/package-release.py` формує `release/private/TarON-Blinds-2026-11-09-v1.1.2/` і ZIP поруч. Пакет містить персональні образи, ключі, картки доступу, SHA-256, інструмент встановлення та інструкції. Бінарні образи теж містять ключі: пакет приватний. База, Cloudflare OAuth і серверний ключ бота до нього не входять.

blind-01 (COM12, MAC 7C:E8:B1:D1:78:7C) перевірена через USB, TP-Link_BDA8, справжні Cloudflare WSS/ACK та OTA. [Апаратний звіт](docs/HARDWARE_VALIDATION_UA.md) відокремлює ці факти від майбутнього приймання моторів. Частину деталей власник ще очікує. Ранні пакети 1.0.0 перенесені в private/archive й не придатні для встановлення.

У 1.1.2 реально перевірено recovery пошкодженого OTA та bootloader rollback контрольованого pending_verify образу. Восьмигодинний USB-прогін триває; зафіксовано періодичні LAN-таймаути, стабільність ще не підтверджена. Пакет є поточним перевіреним комплектом образів, а не завершеним фізичним прийманням ТЗ.

Перша установка — USB, з від'єднаними 12 В. Плата повинна мати ESP32-C3 і flash від 4 MiB. Для 12 В / 1 А дозволено один активний мотор; достатність струму ще потрібно виміряти.

## Автономний розклад P2

[Кеш розкладів](docs/SCHEDULE_CACHE_UA.md): 1–24 години, до 32 подій на плату, збережений журнал спроб, один виконавець і локальний дозвіл. Налаштування: Ролети → Розклади → Автономний розклад. Початково вимкнений; захист калібрування й опорної точки збережений. Інші P2-функції цим випуском не додаються.

## Відтворення

Node 22, C++17, Python з ESPHome 2026.10.2. З цього каталогу: `npm ci`, `npm test`, `npm run contracts`, `npm run test:core`. Для Zig: `CXX` шлях до zig.exe, `CXX_IS_ZIG=1`. На цьому Windows для native executable використано `TARON_TEST_ROOT=C:/taron-build/host-tests`; для local workerd — короткий каталог поза Documents.

`python tools/validate-esphome.py` перевіряє генерацію C++. Повну цільову збірку виконує `python tools/build-firmware.py --device blind-01 --secrets-dir private`; потрібні ESP-IDF toolchain, короткий `TARON_BUILD_ROOT`, Python dependencies. SDK та SHA-256 джерел записані в manifest.

`node tools/provision.mjs` створює унікальні секрети лише при першому запуску; наявні не ротує. `private/`, `.build/`, `release/private/`, `secrets.yaml` виключено з Git. `tools/integration-local.mjs` прив'язаний до localhost; не використовувати імітатори проти production.

## Походження

[MakerWorld](https://makerworld.com/uk/models/3292116-smart-roller-blind-motor-esp32-home-assistant), [авторська прошивка nik-po](https://github.com/nik-po/nik.po-roller-blind/tree/1ec8df0decfcba6305711db5533e1f5c1a94a739). GPIO й механіка спираються на авторський проєкт; моторний автомат, майстер та інтеграція TarON змінені. CC BY-NC-SA 4.0 та атрибуція — [LICENSE.md](LICENSE.md).
