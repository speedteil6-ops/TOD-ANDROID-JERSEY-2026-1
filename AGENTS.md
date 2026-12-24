# TOD-ANDROID-JERSEY-2026

Android-проект на Java 17, JNI и C++17. В корне проекта находятся Gradle Wrapper, настройки AGP и Android-модуль `app`.

- `app/src/main/java` содержит Activity и обработчики Android Surface.
- `app/src/main/cpp/platform` содержит JNI, поток рендеринга и EGL. Постоянное состояние Android передаётся потокобезопасно. Любые операции с EGL и GLES выполняет поток рендеринга. Callback уничтожения Surface ждёт подтверждения освобождения старого окна.
- `app/src/main/cpp/engine` содержит интерфейс для будущего движка и графический smoke test. После потери контекста сбрасывайте идентификаторы GPU без GL-вызовов. Восстанавливайте ресурсы в `createGraphics`.
- `app/src/main/cpp/assets` содержит VFS, `ByteSource` и статическую библиотеку `tod_archive_core`. `GameData` по умолчанию использует `TodNazDecoder` и `TodMainDecoder`. Нагрузку на память и особенности форматов описывает `docs/archive-core.md`.
- `tests` собирает ту же архивную библиотеку для Android и POSIX. Опция CMake `TOD_ENABLE_UBSAN` включает UBSan для библиотеки и тестов. Оригинальные контрольные файлы хранятся вне репозитория, а `TOD_DEMO_FIXTURES` указывает CTest, где взять шесть MAIN и `blocks.naz`.
- `scripts` содержит подготовку контрольных данных, упаковщик исходников и проверку APK. `.github/workflows/android.yml` описывает тесты, Android-сборку, проверку каждого ELF PT_LOAD и публикацию артефактов. `site` содержит статическую страницу скачивания.

Сохраняйте владение ресурсами через RAII. Не удерживайте mutex очереди состояния во время вызовов EGL или join. Используйте Gradle Wrapper и arm64-v8a. При добавлении библиотек сохраняйте совместимость с 16 KB в ELF и ZIP. Документируйте интеграцию в `docs`.
