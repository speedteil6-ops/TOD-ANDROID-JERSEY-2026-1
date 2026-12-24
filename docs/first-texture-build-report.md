# TOD Android — startup image integration update (2026-12-23)

## Итог текущего этапа

В существующем Android-проекте доработан сценарий показа стартовой заставки Total Overdose:

- Android при каждом запуске атомарно подготавливает актуальную bundled-копию `shared.main`, вместо того чтобы без проверки доверять старому файлу из `filesDir`;
- окно переводится в immersive fullscreen, чтобы системные панели не закрывали изображение;
- диагностические элементы интерфейса скрыты по умолчанию; инструменты импорта `blocks.naz` доступны долгим нажатием на экран;
- штатный путь выбирает `LoadscreenEngine` после успешного поиска и DXT1-декодирования ресурса;
- после успешного `glTexImage2D` в Logcat выводится явное сообщение о загрузке RGBA8-текстуры;
- при недоступности текстуры больше не показывается вращающийся тестовый треугольник: используется чёрный диагностический экран, а причина записывается в Logcat.

Это изменения исходного проекта, не доказательство запуска новой сборки на телефоне.

## Подтверждённые данные ресурса

Текстура хранится внутри `app/src/main/assets/shared.main`, а не отдельным BMP-файлом в ZIP.

- путь: `/data/Textures/Hud/LoadScreens/pc_lores/start_loadscreen.bmp`;
- индекс: 956;
- тип: texture;
- разрешение: 1024 × 512;
- DXT1 payload: 262,144 байта;
- результат декодирования: RGBA8.

`shared.main` не изменялся. SHA-256 исходного файла: `9d99fd516751b9518b6a053e51847eeb5f8f122a5c36878cc38c7d70c556888e`.

## Изменённые файлы

1. `app/src/main/java/dev/todjersey/android/MainActivity.java`
   - актуальная bundled-копия `shared.main` обновляется при старте;
   - immersive fullscreen;
   - инструменты импорта скрыты до долгого нажатия.
2. `app/src/main/res/values/strings.xml`
   - название статуса обновлено с тестового smoke-текста на startup texture.
3. `app/src/main/cpp/engine/smoke_engine.cpp`
   - диагностическое сообщение об успешной загрузке текстуры в GLES;
   - вместо тестового вращающегося треугольника при ошибке показывается чёрный экран.
4. `docs/first-texture-build-report.md`
   - этот отчёт.

Существующий `shared.main`, JNI, RenderThread, EGL, Resource Pipeline, декодер DXT1, GLES renderer и функции импорта `blocks.naz` сохранены.

## Проверки

| Проверка | Результат |
|---|---|
| `tod_archive_tests` | PASS |
| `tod_dxt1_tests` | PASS |
| `tod_startup_texture_tests` на bundled `shared.main` | PASS |
| Python tests `scripts/test_verify_apk.py` | 5/5 PASS |
| CTest полный набор | 3/9 PASS; 6 архивных тестов требуют `blocks.naz` и языковые MAIN fixtures, отсутствующие в приложенных архивах |
| Android Gradle `:app:assembleDebug` | BLOCKED: `UnknownHostException: services.gradle.org` при скачивании Gradle 8.9 |
| Android SDK / NDK / Build Tools | отсутствуют в этой среде |
| APK, ARM64 native libs, ELF 16 KB, `zipalign` | NOT VERIFIED — APK не собран |
| Новая сборка на Samsung Galaxy A53 5G | NOT RUN |
| Реальное отображение заставки на устройстве | NOT VERIFIED |

## Что означает скриншот smoke test

Предоставленный скриншот показывает работу предыдущего graphics smoke test: EGL/GLES выводит цветной треугольник. Он не подтверждает отображение startup-текстуры. После текущих изменений треугольник исключён из fallback-сценария, но фактическое изображение можно подтвердить только после Android-сборки и запуска APK на устройстве.

## Сборка на Android-хосте

Требуются JDK 17, Android SDK Platform 35, Build Tools 35.0.0, NDK 27.0.12077973 и CMake 3.22.1. Команда:

```sh
./gradlew --no-daemon :app:assembleDebug
```

После успешной сборки следует проверить APK на `arm64-v8a`, ELF `PT_LOAD` alignment 16 KB и ZIP alignment, затем установить и проверить на Galaxy A53 5G. Не считать APK рабочим на устройстве до этой проверки.
