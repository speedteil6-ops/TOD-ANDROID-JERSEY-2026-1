# TOD-ANDROID-JERSEY-2026

Нативная основа Android ARM64 для порта Total Overdose. Java Activity передаёт жизненный цикл через JNI в C++17. Выделенный поток управляет EGL и GLES 3.0. Архивное ядро читает центральный каталог NAZ и таблицу ресурсов MAIN через `ByteSource`. Android-приложение пока запускает графический smoke test. Для полноценной игры требуется интеграция Kapow Engine и игровых ресурсов.

## Требования

| Компонент | Версия |
| --- | --- |
| JDK | 17 |
| Gradle Wrapper | 8.9 |
| Android Gradle Plugin | 8.7.3 |
| Android SDK | compileSdk 35, targetSdk 35, minSdk 26 |
| Build Tools | 35.0.0 |
| Android NDK | 27.0.12077973 |
| CMake | 3.22.1 |
| ABI и графика | arm64-v8a, OpenGL ES 3.0 |

## Локальная сборка

Распакуйте архив и откройте корень проекта в Android Studio. Выберите JDK 17 для Gradle. Установите указанные версии через SDK Manager или `sdkmanager` и укажите путь к SDK в Android Studio либо через `ANDROID_HOME`.

```sh
sdkmanager "platform-tools" "platforms;android-35" "build-tools;35.0.0" "ndk;27.0.12077973" "cmake;3.22.1"
./gradlew --no-daemon :app:assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

В Windows используйте `gradlew.bat`. Debug APK устанавливается на ARM64-устройство с Android 8.0 или новее и поддержкой GLES 3.0.

## Проверки и интеграция

- [Проверки APK и проверка на устройстве](docs/verification.md)
- [Точки подключения Kapow, VFS, NAZ и MAIN](docs/integration.md)
- [Форматы архивов и запуск тестов](docs/archive-core.md)
- [Основа конвейера декодирования игровых ресурсов](docs/resource-pipeline.md)
- [Карта исходников и отчёт по этапу](docs/stage-1.md)

В GitHub Actions предусмотрены CTest и UBSan для архивного ядра, сборка ARM64 debug APK через Gradle Wrapper и проверка выравнивания ELF и ZIP. Для сверки всех шести MAIN с PC-демоверсией подготовьте файлы и укажите каталог `TOD_DEMO_FIXTURES` по инструкции архивного ядра.

Команда `python3 scripts/package_source.py` создаёт `site/downloads/TOD-ANDROID-JERSEY-2026.zip` с исходниками, документацией и тестами. Тот же архив публикуется со страницы скачивания проекта.


## First real Total Overdose texture preview

The Android app now bundles the extracted PC demo `shared.main` (from the user-provided `blocks.naz`) so its first launch can display the real `/data/Textures/Hud/LoadScreens/pc_lores/start_loadscreen.bmp` resource without importing the full 124 MiB archive. The app builds the MAIN descriptor index, decodes the 1024x512 DXT1 payload to RGBA8 on the RenderThread, and uploads it to OpenGL ES 3.0. Importing `blocks.naz` replaces the bundled MAIN source and requests a RenderThread engine reload. If the resource is missing or invalid, the original triangle smoke fallback remains available.

The DXT1 decoder and real demo-resource integration are covered by Host C++ tests. These tests do not constitute an Android APK build or device test. Build a Debug APK in an Android SDK environment with the pinned Gradle/AGP/JDK/NDK versions using `./gradlew :app:assembleDebug`.
