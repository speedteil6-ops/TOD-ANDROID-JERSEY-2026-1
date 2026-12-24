# Первый реальный игровой ресурс: startup loadscreen

## Подтверждённые данные из пользовательского `blocks.naz`

- SHA-256 архива: `2c569eac1d41f53cb34729b9332324d1f1467ecbed0176869c9a28570ebcd170`
- Размер архива: `129,666,427` байт.
- В NAZ найден общий MAIN: `data_pc/overdose_the_game/overdosestandalonedemo/shared/overdosestandalonedemo.main`.
- Размер MAIN: `13,867,552` байта.
- `FILE_COUNT`: `1206`; PC descriptor index успешно построен на всех 1206 записях.
- Ресурс `/data/Textures/Hud/LoadScreens/pc_lores/start_loadscreen.bmp` найден по индексу `956`.
- Тип ресурса: `0` (`MainAssetType::texture`).
- Смещение дескриптора в INFO: `2,996,560`.
- Смещение payload в MAIN: `10,941,136`.
- Размер payload: `262,144` байта.
- Размерность `1024x512` и сырой DXT1 подтверждены декодированием: 1024/4 * 512/4 * 8 = 262,144 байта.
- SHA-256 payload: `6b05f47c2d794ea7928849c74d47c3737f44d617ec9302f7b7a5533da020a4b0`.
- Результат декодирования визуально проверен: оригинальная заставка Total Overdose с логотипом и главным героем.

## Реализация

- Добавлен CPU DXT1 -> RGBA8 декодер с проверкой размеров, диапазонов и прозрачного режима DXT1.
- RenderThread загружает shared MAIN из `blocks.naz`, строит PC descriptor index, выбирает точный путь ресурса и декодирует payload.
- Для первого запуска в Android assets включён извлечённый из пользовательского NAZ `shared.main` (13,867,552 байта). Он копируется в `files/game-data/shared.main`; поэтому заставка доступна без импорта 124 MiB архива.
- При наличии `blocks.naz` приложение предпочитает его; импорт архива запрашивает безопасную пересборку Engine на RenderThread.
- При отсутствии/ошибке ресурса остаётся исходный graphics smoke fallback.
- EGL, JNI, Surface lifecycle и отдельный RenderThread сохранены. Загрузка/декодирование начального ресурса выполняется на RenderThread, а не в UI callback.

## Проверки

- Host C++17 + UBSan: 9/9 CTest пройдены, включая все шесть MAIN из демо, DXT1 unit tests и интеграционную проверку реального startup texture.
- Android Gradle APK не собран в этой среде: Gradle wrapper не смог скачать Gradle 8.9 из-за отсутствия сетевого DNS; Android SDK/NDK не установлены в окружении.
- APK на Samsung Galaxy A53 5G не запускался и не проверялся.

Host tests are not Android APK or device tests.
