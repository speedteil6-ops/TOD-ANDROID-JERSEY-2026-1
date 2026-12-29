package dev.todjersey.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.widget.Toast;
import android.net.Uri;
import android.os.Bundle;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.ArrayList;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public final class MainActivity extends Activity
        implements SurfaceHolder.Callback {

    private static final int PICK_NAZ = 4102;
    private static final int PICK_BIK = 4105;
    private static final int SAVE_DIAGNOSTICS = 4103;
    private static final int SAVE_ENGINE_REPORT = 4104;

    private SurfaceView surfaceView;
    private TextView status;
    private TextView rendererStatus;
    private Button importButton;
    private Button binkImportButton;
    private Button diagnosticsButton;
    private Button exportButton;
    private Button loadButton;
    private Button logsButton;
    private Button stopStartButton;
    private Button engineReportButton;
    private Button ramButton;
    private Button animationButton;
    private Button movieSearchButton;
    private Button modelScanButton;
    private LinearLayout diagnosticsPanel;

    private long nativeHandle = 0;
    private boolean surfaceAvailable = false;
    private boolean resumed = false;
    private boolean nativeLoaded = false;
    private boolean diagnosticsVisible = false;
    private boolean loadTestEnabled = false;
    private boolean ramPreviewEnabled = false;
    private boolean originalAnimationEnabled = false;
    private boolean userPaused = false;

    private Surface attachedSurface = null;
    private int surfaceWidth = 0;
    private int surfaceHeight = 0;
    private int surfaceRetryCount = 0;
    private String pendingReport = "";

    private final Runnable surfaceAttachRetry = new Runnable() {
        @Override
        public void run() {
            if (nativeHandle == 0) return;
            Surface current = surfaceView.getHolder().getSurface();
            if (current != null && current.isValid()) {
                attachSurface();
                return;
            }
            if (++surfaceRetryCount <= 40) {
                mainHandler.postDelayed(this, 250);
            } else {
                recordSurfaceEvent("Surface unavailable after 10 seconds.");
            }
        }
    };

    private final ExecutorService ioExecutor =
            Executors.newSingleThreadExecutor();

    private final Handler mainHandler =
            new Handler(Looper.getMainLooper());

    private final Runnable rendererStatusPoll = new Runnable() {
        @Override
        public void run() {
            if (nativeHandle != 0 && nativeLoaded) {
                try {
                    String current = nativeGetRendererStatus(nativeHandle);
                    rendererStatus.setText("Renderer: " + current);
                } catch (Exception error) {
                    rendererStatus.setText(
                            "Renderer status error: " + error.getMessage());
                }
                mainHandler.postDelayed(this, 500);
            }
        }
    };

    private static native String nativeValidateNaz(String directory);
    private static native String nativeExtractNazEntry(String directory, String entryPath, String outputPath);
    private static native String nativeValidateTextures(String directory);
    private static native String nativeValidateModels(String directory);
    private static native String nativeGetRendererStatus(long handle);
    private static native void nativeSetLoadTest(long handle, boolean enabled);
    private static native void nativeSetRamPreviewEnabled(long handle, boolean enabled);
    private static native void nativeSetOriginalAnimationEnabled(long handle, boolean enabled);

    private static native long nativeCreate(String directory);
    private static native boolean nativeSetSurface(long handle, Surface surface);
    private static native void nativeResize(long handle, int width, int height);
    private static native void nativeSetResumed(long handle, boolean resumed);
    private static native void nativeDestroy(long handle);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        try {
            System.loadLibrary("tod_android");
            nativeLoaded = true;
        } catch (UnsatisfiedLinkError error) {
            nativeLoaded = false;
        }

        FrameLayout root = new FrameLayout(this);

        surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(this);
        root.addView(surfaceView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));

        LinearLayout topBar = new LinearLayout(this);
        topBar.setOrientation(LinearLayout.HORIZONTAL);
        topBar.setGravity(Gravity.CENTER_VERTICAL);
        topBar.setPadding(6, 4, 6, 4);
        topBar.setBackgroundColor(0x990b1118);

        importButton = new Button(this);
        importButton.setText("Import blocks.naz");
        topBar.addView(importButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        diagnosticsButton = new Button(this);
        diagnosticsButton.setText("МЕНЮ");
        topBar.addView(diagnosticsButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        exportButton = new Button(this);
        exportButton.setText("Отчёт");
        topBar.addView(exportButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        binkImportButton = new Button(this);
        binkImportButton.setText("Импорт BIK");
        topBar.addView(binkImportButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        styleTopButton(importButton);
        styleTopButton(binkImportButton);
        styleTopButton(diagnosticsButton);
        styleTopButton(exportButton);

        FrameLayout.LayoutParams topParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP);
        root.addView(topBar, topParams);

        LinearLayout actionBar = new LinearLayout(this);
        actionBar.setOrientation(LinearLayout.HORIZONTAL);
        actionBar.setGravity(Gravity.CENTER_VERTICAL);
        actionBar.setPadding(6, 2, 6, 2);
        actionBar.setBackgroundColor(0x990b1118);

        loadButton = new Button(this);
        loadButton.setText("Нагрузка: ВЫКЛ");
        actionBar.addView(loadButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        logsButton = new Button(this);
        logsButton.setText("Логи");
        actionBar.addView(logsButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        stopStartButton = new Button(this);
        stopStartButton.setText("СТОП");
        actionBar.addView(stopStartButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        engineReportButton = new Button(this);
        engineReportButton.setText("Отчёт движка");
        actionBar.addView(engineReportButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        styleTopButton(loadButton);
        styleTopButton(logsButton);
        styleTopButton(stopStartButton);
        styleTopButton(engineReportButton);

        FrameLayout.LayoutParams actionParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP);
        actionParams.topMargin = dp(50);
        root.addView(actionBar, actionParams);

        LinearLayout gameBar = new LinearLayout(this);
        gameBar.setOrientation(LinearLayout.HORIZONTAL);
        gameBar.setGravity(Gravity.CENTER_VERTICAL);
        gameBar.setPadding(6, 2, 6, 2);
        gameBar.setBackgroundColor(0x990b1118);

        ramButton = new Button(this);
        ramButton.setText("Загрузить Рама");
        gameBar.addView(ramButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        animationButton = new Button(this);
        animationButton.setText("Анимация Рама");
        animationButton.setEnabled(false);
        gameBar.addView(animationButton, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));

        styleTopButton(ramButton);
        styleTopButton(animationButton);

        FrameLayout.LayoutParams gameParams = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP);
        gameParams.topMargin = dp(102);
        root.addView(gameBar, gameParams);

        loadButton.setOnClickListener(v -> toggleLoadTest());
        logsButton.setOnClickListener(v -> showLogs());
        stopStartButton.setOnClickListener(v -> toggleUserPause());
        engineReportButton.setOnClickListener(v -> exportEngineReport());
        ramButton.setOnClickListener(v -> toggleRamPreview());
        animationButton.setOnClickListener(v -> toggleOriginalAnimation());

        diagnosticsPanel = new LinearLayout(this);
        diagnosticsPanel.setOrientation(LinearLayout.VERTICAL);
        diagnosticsPanel.setPadding(12, 8, 12, 8);
        diagnosticsPanel.setBackgroundColor(0xf2101820);
        diagnosticsPanel.setVisibility(View.GONE);
        diagnosticsPanel.setClickable(true);
        diagnosticsPanel.setFocusable(true);

        status = new TextView(this);
        status.setTextColor(0xffeeeeee);
        status.setTextSize(12);
        status.setMaxLines(9);
        status.setText("Ожидание файла blocks.naz.");
        diagnosticsPanel.addView(status,
                new LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT));

        rendererStatus = new TextView(this);
        rendererStatus.setTextColor(0xff00ff88);
        rendererStatus.setTextSize(13);
        rendererStatus.setText("Renderer: NOT_STARTED");
        diagnosticsPanel.addView(rendererStatus,
                new LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT));

        movieSearchButton = new Button(this);
        movieSearchButton.setText("Найти вступление в blocks.naz");
        styleTopButton(movieSearchButton);
        diagnosticsPanel.addView(movieSearchButton,
                new LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT));
        movieSearchButton.setOnClickListener(v -> searchAndExtractIntroBik());

        modelScanButton = new Button(this);
        modelScanButton.setText("Проверить модели окружения");
        styleTopButton(modelScanButton);
        diagnosticsPanel.addView(modelScanButton,
                new LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT));
        modelScanButton.setOnClickListener(v -> scanModelsInBackground());

        FrameLayout.LayoutParams diagnosticsParams =
                new FrameLayout.LayoutParams(
                        FrameLayout.LayoutParams.MATCH_PARENT,
                        FrameLayout.LayoutParams.WRAP_CONTENT,
                        Gravity.TOP);
        diagnosticsParams.topMargin = dp(154);
        diagnosticsPanel.setElevation(dp(8));
        root.addView(diagnosticsPanel, diagnosticsParams);

        setContentView(root);

        importButton.setEnabled(nativeLoaded);
        binkImportButton.setEnabled(nativeLoaded);
        importButton.setOnClickListener(v -> chooseNaz());
        binkImportButton.setOnClickListener(v -> chooseBink());
        diagnosticsButton.setOnClickListener(v -> showControlMenu());
        exportButton.setOnClickListener(v -> exportDiagnostics());

        // App updates preserve internal files. Reuse an already imported archive
        // so users never need to upload/copy the large blocks.naz again.
        mainHandler.postDelayed(() -> {
            File directory = new File(getFilesDir(), "game-data");
            File archive = new File(directory, "blocks.naz");
            if (nativeLoaded && nativeHandle == 0 && archive.isFile()
                    && archive.length() > 0) {
                status.setText("Найден ранее импортированный blocks.naz. Повторный импорт не нужен.");
                startRenderer(directory);
                scanResourceCatalogInBackground(directory);
            } else if (!archive.isFile()) {
                status.setText("Архив blocks.naz не найден в памяти приложения. Повторный импорт потребуется только если архив действительно отсутствует.");
            }
        }, 700);
    }

    private void toggleLoadTest() {
        loadTestEnabled = !loadTestEnabled;
        loadButton.setText(loadTestEnabled ? "Нагрузка: ВКЛ" : "Нагрузка: ВЫКЛ");
        if (nativeHandle != 0 && nativeLoaded) {
            nativeSetLoadTest(nativeHandle, loadTestEnabled);
        }
        status.append(loadTestEnabled
                ? "\nКонтролируемая GPU-нагрузка включена."
                : "\nКонтролируемая GPU-нагрузка выключена.");
    }

    private void toggleRamPreview() {
        if (nativeHandle == 0 || !nativeLoaded) {
            status.append("\nСначала импортируйте blocks.naz и дождитесь запуска движка.");
            return;
        }

        ramPreviewEnabled = !ramPreviewEnabled;
        originalAnimationEnabled = false;
        nativeSetOriginalAnimationEnabled(nativeHandle, false);
        nativeSetRamPreviewEnabled(nativeHandle, ramPreviewEnabled);

        ramButton.setText(ramPreviewEnabled ? "Рам: ВКЛ" : "Загрузить Рама");
        animationButton.setText("Анимация Рама");
        animationButton.setEnabled(ramPreviewEnabled);
        status.append(ramPreviewEnabled
                ? "\nЗапрошена загрузка Ram. Стартовый экран останется доступен при ошибке загрузки."
                : "\nЗапрошен возврат к стабильной стартовой сцене.");
    }

    private void toggleOriginalAnimation() {
        if (!ramPreviewEnabled || nativeHandle == 0 || !nativeLoaded) {
            status.append("\nСначала включите загрузку Рама.");
            return;
        }

        originalAnimationEnabled = !originalAnimationEnabled;
        nativeSetOriginalAnimationEnabled(nativeHandle, originalAnimationEnabled);
        animationButton.setText(originalAnimationEnabled
                ? "Анимация: ВКЛ" : "Анимация Рама");
        status.append(originalAnimationEnabled
                ? "\nЗапрошен поиск и запуск оригинальной анимации Рама."
                : "\nОригинальная анимация остановлена; поза сброшена к bind pose.");
    }

    private void toggleUserPause() {
        userPaused = !userPaused;
        stopStartButton.setText(userPaused ? "СТАРТ" : "СТОП");
        if (nativeHandle != 0 && nativeLoaded) {
            nativeSetResumed(nativeHandle, resumed && !userPaused);
        }
        status.append(userPaused
                ? "\nРендер остановлен кнопкой пользователя."
                : "\nРендер запущен кнопкой пользователя.");
    }

    private void showLogs() {
        logsButton.setEnabled(false);
        ioExecutor.execute(() -> {
            String content;
            File logFile = new File(
                    new File(getFilesDir(), "game-data"), "tod-diagnostics.log");
            if (!logFile.isFile()) {
                content = "Файл логов пока не создан.";
            } else {
                try (java.io.RandomAccessFile input =
                             new java.io.RandomAccessFile(logFile, "r")) {
                    long start = Math.max(0, input.length() - 24 * 1024);
                    input.seek(start);
                    byte[] buffer = new byte[(int)(input.length() - start)];
                    input.readFully(buffer);
                    content = new String(buffer, "UTF-8");
                } catch (Exception error) {
                    content = "Не удалось прочитать лог: " + error.getMessage();
                }
            }

            final String logText = content;
            runOnUiThread(() -> {
                logsButton.setEnabled(true);
                TextView text = new TextView(this);
                text.setText(logText);
                text.setTextIsSelectable(true);
                text.setTextSize(11);
                text.setPadding(dp(12), dp(8), dp(12), dp(8));
                ScrollView scroll = new ScrollView(this);
                scroll.addView(text);
                new AlertDialog.Builder(this)
                        .setTitle("Последние логи движка")
                        .setView(scroll)
                        .setPositiveButton("Закрыть", null)
                        .setNeutralButton("Сохранить отчёт", (dialog, which) ->
                                exportDiagnostics())
                        .show();
            });
        });
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private void styleTopButton(Button button) {
        button.setTextSize(11);
        button.setAllCaps(false);
        button.setPadding(dp(3), dp(2), dp(3), dp(2));
        button.setMinHeight(dp(44));
        button.setMinimumHeight(dp(44));
    }

    private void showControlMenu() {
        final String[] actions = {
                "Импортировать blocks.naz",
                "Импортировать видео BIK",
                "Загрузить / скрыть Рама",
                "Включить / выключить анимацию Рама",
                "Проверить модели окружения",
                "Найти вступление в blocks.naz",
                "Показать / скрыть диагностику",
                "Скопировать отчёт моделей",
                "Сохранить полный отчёт",
                "Отчёт движка и анимации",
                "Показать последние логи",
                "Старт / стоп рендера",
                "GPU-нагрузка (тест)"
        };
        new AlertDialog.Builder(this)
                .setTitle("TOD — главное меню")
                .setItems(actions, (dialog, which) -> {
                    switch (which) {
                        case 0: chooseNaz(); break;
                        case 1: chooseBink(); break;
                        case 2: toggleRamPreview(); break;
                        case 3: toggleOriginalAnimation(); break;
                        case 4: scanModelsInBackground(); break;
                        case 5: searchAndExtractIntroBik(); break;
                        case 6: toggleDiagnostics(); break;
                        case 7: copyModelReport(); break;
                        case 8: exportDiagnostics(); break;
                        case 9: exportEngineReport(); break;
                        case 10: showLogs(); break;
                        case 11: toggleUserPause(); break;
                        case 12: toggleLoadTest(); break;
                        default: break;
                    }
                })
                .setNegativeButton("Закрыть", null)
                .show();
    }

    private void copyModelReport() {
        File reportFile = new File(
                new File(getFilesDir(), "game-data"), "tod-model-diagnostics.txt");
        if (!reportFile.isFile()) {
            Toast.makeText(this, "Сначала запустите «Проверить модели окружения».",
                    Toast.LENGTH_LONG).show();
            return;
        }
        ioExecutor.execute(() -> {
            String content;
            try (FileInputStream input = new FileInputStream(reportFile)) {
                java.io.ByteArrayOutputStream output = new java.io.ByteArrayOutputStream();
                byte[] buffer = new byte[8192];
                int count;
                while ((count = input.read(buffer)) != -1) output.write(buffer, 0, count);
                content = output.toString("UTF-8");
            } catch (Exception error) {
                content = "Не удалось прочитать отчёт: " + error.getMessage();
            }
            final String result = content;
            runOnUiThread(() -> {
                if (result.startsWith("Не удалось прочитать отчёт:")) {
                    Toast.makeText(this, result, Toast.LENGTH_LONG).show();
                    return;
                }
                ClipboardManager clipboard = (ClipboardManager)
                        getSystemService(CLIPBOARD_SERVICE);
                clipboard.setPrimaryClip(ClipData.newPlainText(
                        "TOD model diagnostics", result));
                Toast.makeText(this, "Отчёт скопирован. Вставьте его сюда в чат.",
                        Toast.LENGTH_LONG).show();
            });
        });
    }

    private void toggleDiagnostics() {
        diagnosticsVisible = !diagnosticsVisible;
        diagnosticsPanel.setVisibility(
                diagnosticsVisible ? View.VISIBLE : View.GONE);
        diagnosticsButton.setText(
                diagnosticsVisible ? "Скрыть" : "Диагностика");
        if (diagnosticsVisible) {
            diagnosticsPanel.bringToFront();
        }
    }

    private void showDiagnosticsOnError() {
        if (!diagnosticsVisible) {
            diagnosticsVisible = true;
            diagnosticsPanel.setVisibility(View.VISIBLE);
            diagnosticsButton.setText("Скрыть");
            diagnosticsPanel.bringToFront();
        }
    }

    private void chooseNaz() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, PICK_NAZ);
    }

    private void chooseBink() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, PICK_BIK);
    }

    private void importBinkMovie(Uri uri) {
        binkImportButton.setEnabled(false);
        status.setText("Проверка и копирование оригинального Bink-видео...");
        showDiagnosticsOnError();

        ioExecutor.execute(() -> {
            String result;
            File directory = new File(getFilesDir(), "game-data/cutscene");
            File temporary = new File(directory, "intro_vignette_pc_lores.bik.part");
            File destination = new File(directory, "intro_vignette_pc_lores.bik");

            try {
                if (!directory.isDirectory() && !directory.mkdirs()) {
                    throw new Exception("Cannot create cutscene directory");
                }

                long copied = 0;
                byte[] header = new byte[44];
                int headerBytes = 0;
                try (InputStream input = getContentResolver().openInputStream(uri);
                     FileOutputStream output = new FileOutputStream(temporary, false)) {
                    if (input == null) throw new Exception("Cannot open selected video");
                    byte[] buffer = new byte[256 * 1024];
                    int count;
                    while ((count = input.read(buffer)) != -1) {
                        if (headerBytes < header.length) {
                            int take = Math.min(count, header.length - headerBytes);
                            System.arraycopy(buffer, 0, header, headerBytes, take);
                            headerBytes += take;
                        }
                        output.write(buffer, 0, count);
                        copied += count;
                    }
                    output.getFD().sync();
                }

                if (copied < 44 || headerBytes < 44) {
                    throw new Exception("Bink file is too small or has a truncated header");
                }
                String signature = new String(header, 0, 4, "US-ASCII");
                boolean bink1 = signature.startsWith("BIK");
                boolean bink2 = signature.startsWith("KB2");
                if (!bink1 && !bink2) {
                    throw new Exception("Unsupported video signature: " + signature
                            + " (expected BIK* or KB2*)");
                }
                if (bink2) {
                    throw new Exception("Bink 2 video is not supported by the current "
                            + "Android playback runtime. Only Bink 1 (BIK*) can be played; "
                            + "the previous intro file was left unchanged.");
                }

                long declaredSize = littleEndianU32(header, 4) + 8L;
                long frames = littleEndianU32(header, 8);
                long width = littleEndianU32(header, 20);
                long height = littleEndianU32(header, 24);
                long fpsNumerator = littleEndianU32(header, 28);
                long fpsDenominator = littleEndianU32(header, 32);
                if (frames == 0 || width == 0 || height == 0
                        || width > 7680 || height > 4800
                        || fpsNumerator == 0 || fpsDenominator == 0
                        || declaredSize > copied || declaredSize < 44) {
                    throw new Exception("Bink header values are invalid or inconsistent");
                }

                File backup = new File(directory, "intro_vignette_pc_lores.bik.previous");
                if (backup.exists() && !backup.delete()) {
                    throw new Exception("Cannot remove previous video backup");
                }
                boolean hadPrevious = destination.exists();
                if (hadPrevious && !destination.renameTo(backup)) {
                    throw new Exception("Cannot preserve previous intro video");
                }
                if (!temporary.renameTo(destination)) {
                    if (hadPrevious) backup.renameTo(destination);
                    throw new Exception("Cannot finalize imported Bink video");
                }
                if (backup.exists()) backup.delete();

                result = "Оригинальное видео импортировано и проверено."
                        + "\nФормат: " + (bink1 ? "Bink 1 (" : "Bink 2 (")
                        + signature + ")"
                        + "\nРазмер: " + copied + " байт"
                        + "\nКадры: " + frames
                        + "\nРазрешение: " + width + "x" + height
                        + "\nЧастота: " + fpsNumerator + "/" + fpsDenominator + " fps"
                        + "\nПуть: game-data/cutscene/intro_vignette_pc_lores.bik";
            } catch (Exception error) {
                result = "Импорт Bink не выполнен:\n" + error.getMessage();
            } finally {
                temporary.delete();
            }

            final String message = result;
            runOnUiThread(() -> {
                status.setText(message);
                binkImportButton.setEnabled(true);
                if (message.startsWith("Оригинальное видео импортировано")
                        && nativeHandle != 0 && nativeLoaded) {
                    ramPreviewEnabled = false;
                    originalAnimationEnabled = false;
                    ramButton.setText("Загрузить Рама");
                    animationButton.setText("Анимация Рама");
                    animationButton.setEnabled(false);
                    nativeSetRamPreviewEnabled(nativeHandle, false);
                    status.append("\nЗапрошен запуск импортированной оригинальной кат-сцены.");
                }
                showDiagnosticsOnError();
            });
        });
    }

    private static long littleEndianU32(byte[] data, int offset) {
        return ((long) data[offset] & 0xffL)
                | (((long) data[offset + 1] & 0xffL) << 8)
                | (((long) data[offset + 2] & 0xffL) << 16)
                | (((long) data[offset + 3] & 0xffL) << 24);
    }

    private void exportDiagnostics() {
        exportButton.setEnabled(false);
        String date = new SimpleDateFormat(
                "yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date());

        String liveRendererStatus = rendererStatus.getText().toString();
        if (nativeHandle != 0 && nativeLoaded) {
            try {
                liveRendererStatus = nativeGetRendererStatus(nativeHandle);
            } catch (Exception error) {
                liveRendererStatus = "STATUS_READ_FAILED: " + error.getMessage();
            }
        }
        StringBuilder report = new StringBuilder();
        report.append("TOD ANDROID JERSEY DIAGNOSTICS\n")
                .append("Date: ").append(date).append('\n')
                .append("Native library loaded: ").append(nativeLoaded).append('\n')
                .append("Renderer status: Renderer: ").append(liveRendererStatus)
                .append("\nLoad test enabled: ").append(loadTestEnabled)
                .append("\nUser paused: ").append(userPaused)
                .append("\n\nAPPLICATION STATUS:\n")
                .append(status.getText()).append("\n\n");

        File directory = new File(getFilesDir(), "game-data");
        File logFile = new File(directory, "tod-diagnostics.log");
        report.append("NATIVE DIAGNOSTICS LOG (snapshot before export):\n");
        if (logFile.isFile()) {
            try (FileInputStream input = new FileInputStream(logFile)) {
                byte[] buffer = new byte[8192];
                int count;
                while ((count = input.read(buffer)) != -1) {
                    report.append(new String(buffer, 0, count, "UTF-8"));
                }
            } catch (Exception error) {
                report.append("Could not read native log: ")
                        .append(error.getMessage()).append('\n');
            }
        } else {
            report.append("Native log not found.\n");
        }

        final String baseReport = report.toString();
        ioExecutor.execute(() -> {
            String catalog;
            File catalogFile = new File(directory, "tod-resource-catalog.txt");
            if (catalogFile.isFile()) {
                StringBuilder cachedCatalog = new StringBuilder();
                try (FileInputStream input = new FileInputStream(catalogFile)) {
                    byte[] buffer = new byte[8192];
                    int count;
                    while ((count = input.read(buffer)) != -1) {
                        cachedCatalog.append(new String(buffer, 0, count, "UTF-8"));
                    }
                    catalog = cachedCatalog.toString();
                } catch (Exception error) {
                    catalog = "NAZ CATALOG CACHE READ FAILED: " + error.getMessage();
                }
            } else {
                catalog = "NAZ CATALOG NOT CACHED. Re-import blocks.naz to create "
                        + "the resource catalog before the renderer starts.";
            }

            final String completeReport = baseReport
                    + "\n\nNAZ RESOURCE CATALOG (cached; no archive rescan):\n"
                    + catalog + "\n";
            runOnUiThread(() -> {
                pendingReport = completeReport;
                Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("text/plain");
                intent.putExtra(Intent.EXTRA_TITLE, "tod-diagnostics.txt");
                exportButton.setEnabled(true);
                startActivityForResult(intent, SAVE_DIAGNOSTICS);
            });
        });
    }

    private void exportEngineReport() {
        engineReportButton.setEnabled(false);
        final String date = new SimpleDateFormat(
                "yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date());
        String liveRendererStatus = rendererStatus.getText().toString();
        if (nativeHandle != 0 && nativeLoaded) {
            try {
                liveRendererStatus = nativeGetRendererStatus(nativeHandle);
            } catch (Exception error) {
                liveRendererStatus = "STATUS_READ_FAILED: " + error.getMessage();
            }
        }
        final String rendererSnapshot = liveRendererStatus;
        final File directory = new File(getFilesDir(), "game-data");
        ioExecutor.execute(() -> {
            StringBuilder report = new StringBuilder();
            String rendererHeadline = rendererSnapshot;
            int firstBreak = rendererHeadline.indexOf('\n');
            if (firstBreak >= 0) rendererHeadline = rendererHeadline.substring(0, firstBreak);
            if (rendererHeadline.length() > 300) rendererHeadline = rendererHeadline.substring(0, 300);
            report.append("TOD ANIMATION DIAGNOSTIC — SHORT REPORT\n")
                    .append("Date: ").append(date).append('\n')
                    .append("Device: ").append(Build.MANUFACTURER).append(" ")
                    .append(Build.MODEL).append(" / Android ")
                    .append(Build.VERSION.RELEASE).append('\n')
                    .append("Renderer headline: ").append(rendererHeadline).append('\n')
                    .append("Ram preview: ").append(ramPreviewEnabled).append('\n')
                    .append("Original animation requested: ")
                    .append(originalAnimationEnabled).append('\n')
                    .append("User paused: ").append(userPaused).append('\n')
                    .append("blocks.naz present: ")
                    .append(new File(directory, "blocks.naz").isFile()).append('\n')
                    .append("\n[ANIMATION-RELATED DIAGNOSTICS]\n");
            final String[] terms = {
                "animation", "anim_", "clip", "frame", "track",
                "bone", "channel", "key", "pose", "ram", "pivot"
            };
            int matched = 0;
            for (String line : rendererSnapshot.split("\\r?\\n")) {
                String lower = line.toLowerCase(Locale.US);
                boolean relevant = false;
                for (String term : terms) {
                    if (lower.contains(term)) {
                        relevant = true;
                        break;
                    }
                }
                if (!relevant) continue;
                if (line.length() > 500) line = line.substring(0, 500) + " [TRUNCATED]";
                report.append("ENGINE: ").append(line).append('\n');
                if (++matched >= 120) break;
            }
            File logFile = new File(directory, "tod-diagnostics.log");
            if (matched < 120 && logFile.isFile()) {
                try (java.io.BufferedReader reader = new java.io.BufferedReader(
                        new java.io.InputStreamReader(
                                new FileInputStream(logFile), "UTF-8"))) {
                    String line;
                    while (matched < 120 && (line = reader.readLine()) != null) {
                        String lower = line.toLowerCase(Locale.US);
                        boolean relevant = false;
                        for (String term : terms) {
                            if (lower.contains(term)) {
                                relevant = true;
                                break;
                            }
                        }
                        if (!relevant) continue;
                        if (line.length() > 500) line = line.substring(0, 500) + " [TRUNCATED]";
                        report.append("LOG: ").append(line).append('\n');
                        ++matched;
                    }
                } catch (Exception error) {
                    report.append("LOG READ FAILED: ").append(error.getMessage()).append('\n');
                }
            }
            if (matched == 0) {
                report.append("No animation-related diagnostics were exposed by the engine or log.\n");
            } else if (matched >= 120) {
                report.append("[STOPPED AFTER 120 MATCHING LINES]\n");
            }
            final String completeReport = report.toString();
            runOnUiThread(() -> {
                pendingReport = completeReport;
                Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("text/plain");
                intent.putExtra(Intent.EXTRA_TITLE, "tod-animation-report.txt");
                engineReportButton.setEnabled(true);
                startActivityForResult(intent, SAVE_ENGINE_REPORT);
            });
        });
    }
    @Override
    protected void onActivityResult(
            int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);

        if (requestCode == SAVE_DIAGNOSTICS || requestCode == SAVE_ENGINE_REPORT) {
            if (resultCode == RESULT_OK && data != null
                    && data.getData() != null) {
                Uri uri = data.getData();
                final String report = pendingReport;
                final int reportRequestCode = requestCode;

                ioExecutor.execute(() -> {
                    try {
                        byte[] reportBytes = report.getBytes("UTF-8");
                        if (reportBytes.length == 0) {
                            throw new Exception("Report content is empty; nothing was written");
                        }

                        // Explicit truncate-and-write mode avoids provider-specific
                        // ambiguity in the default "w" mode of ACTION_CREATE_DOCUMENT.
                        try (OutputStream output =
                                     getContentResolver().openOutputStream(uri, "wt")) {
                            if (output == null) {
                                throw new Exception("Cannot open output file");
                            }
                            output.write(reportBytes);
                            output.flush();
                        } // Close before reporting success to the UI.

                        long providerSize = -1;
                        try (android.database.Cursor cursor =
                                     getContentResolver().query(
                                             uri,
                                             new String[]{android.provider.OpenableColumns.SIZE},
                                             null, null, null)) {
                            if (cursor != null && cursor.moveToFirst()) {
                                int sizeColumn = cursor.getColumnIndex(
                                        android.provider.OpenableColumns.SIZE);
                                if (sizeColumn >= 0 && !cursor.isNull(sizeColumn)) {
                                    providerSize = cursor.getLong(sizeColumn);
                                }
                            }
                        } catch (Exception ignored) {
                            // Some document providers do not expose a size column.
                        }

                        final long savedSize = providerSize;
                        runOnUiThread(() -> status.append(
                                (reportRequestCode == SAVE_ENGINE_REPORT
                                        ? "\nEngine report saved: "
                                        : "\nDiagnostics saved: ")
                                + reportBytes.length + " bytes written; provider size="
                                + (savedSize >= 0 ? savedSize : "unavailable") + "."));
                    } catch (Exception error) {
                        runOnUiThread(() ->
                                status.append("\nExport failed: "
                                        + error.getMessage()));
                    }
                });
            } else if (requestCode == SAVE_ENGINE_REPORT) {
                runOnUiThread(() -> engineReportButton.setEnabled(true));
            }
            return;
        }

        if (requestCode == PICK_BIK) {
            if (resultCode != RESULT_OK || data == null || data.getData() == null) {
                return;
            }
            importBinkMovie(data.getData());
            return;
        }

        if (requestCode != PICK_NAZ || resultCode != RESULT_OK
                || data == null || data.getData() == null) {
            return;
        }

        Uri uri = data.getData();
        importButton.setEnabled(false);
        status.setText("Копирование blocks.naz...");
        showDiagnosticsOnError();
        // Keep this stability build isolated: do not scan the 129 MB archive
        // before the first frame. The resource indexer will be enabled once
        // the actual map/scene decoder is ready.
        ioExecutor.execute(() -> {
            String result;
            boolean imported = false;
            File directory = new File(getFilesDir(), "game-data");
            File temporary = new File(directory, "blocks.naz.part");
            File destination = new File(directory, "blocks.naz");

            try {
                if (!directory.isDirectory() && !directory.mkdirs()) {
                    throw new Exception("Cannot create game-data directory");
                }

                long copied = 0;
                try (InputStream input =
                             getContentResolver().openInputStream(uri);
                     FileOutputStream output =
                             new FileOutputStream(temporary, false)) {
                    if (input == null) {
                        throw new Exception("Cannot open selected file");
                    }
                    byte[] buffer = new byte[256 * 1024];
                    int count;
                    while ((count = input.read(buffer)) != -1) {
                        output.write(buffer, 0, count);
                        copied += count;
                    }
                    output.getFD().sync();
                }

                if (copied == 0) {
                    throw new Exception("Selected file is empty");
                }
                File backup = new File(directory, "blocks.naz.previous");
                if (backup.exists() && !backup.delete()) {
                    throw new Exception("Cannot remove previous backup");
                }
                boolean hadPreviousArchive = destination.exists();
                if (hadPreviousArchive && !destination.renameTo(backup)) {
                    throw new Exception("Cannot preserve previous blocks.naz");
                }
                if (!temporary.renameTo(destination)) {
                    if (hadPreviousArchive) {
                        backup.renameTo(destination);
                    }
                    throw new Exception("Cannot finalize blocks.naz");
                }
                if (backup.exists()) {
                    backup.delete();
                }

                runOnUiThread(() -> status.setText(
                        "Архив скопирован. Запуск 10-секундного теста графики..."));

                String catalog =
                        "RESOURCE INDEX SKIPPED FOR STARTUP STABILITY TEST\n"
                        + "blocks.naz copied: " + copied + " bytes\n"
                        + "Model preview: disabled\n"
                        + "Ram animation scan: disabled\n"
                        + "Reason: first-frame stability is being tested without "
                        + "the full archive scan.\n"
                        + "Map, mission and cutscene decoding remain a separate "
                        + "implementation step.\n";

                boolean catalogSaved = false;
                try (FileOutputStream catalogOutput = new FileOutputStream(
                        new File(directory, "tod-resource-catalog.txt"), false)) {
                    catalogOutput.write(catalog.getBytes("UTF-8"));
                    catalogOutput.getFD().sync();
                    catalogSaved = true;
                } catch (Exception catalogError) {
                    catalog += "\nCATALOG CACHE WRITE FAILED: "
                            + catalogError.getMessage();
                }

                result = "blocks.naz успешно импортирован."
                        + "\nРазмер файла: " + copied + " байт."
                        + "\nКаталог ресурсов: "
                        + (catalogSaved ? "сохранён." : "не сохранён; см. отчёт.");
                imported = true;
            } catch (Exception error) {
                result = "Import failed:\n" + error.getMessage();
            } finally {
                temporary.delete();
            }

            final String message = result;
            final boolean success = imported;
            runOnUiThread(() -> {
                status.setText(message);
                importButton.setEnabled(true);
                if (success) {
                    diagnosticsVisible = false;
                    diagnosticsPanel.setVisibility(View.GONE);
                    diagnosticsButton.setText("Диагностика");
                    startRenderer(directory);
                    scanResourceCatalogInBackground(directory);
                } else {
                    showDiagnosticsOnError();
                }
            });
        });
    }


    private void scanModelsInBackground() {
        if (!nativeLoaded) {
            status.setText("Native library is not loaded.");
            return;
        }
        modelScanButton.setEnabled(false);
        status.setText("Проверка моделей окружения во всех MAIN из blocks.naz...");
        ioExecutor.execute(() -> {
            String report;
            File directory = new File(getFilesDir(), "game-data");
            try {
                report = nativeValidateModels(directory.getAbsolutePath());
                if (report == null || report.trim().isEmpty()) {
                    throw new Exception("Native model scanner returned an empty report");
                }
                File outputFile = new File(directory, "tod-model-diagnostics.txt");
                try (FileOutputStream output = new FileOutputStream(outputFile, false)) {
                    output.write(report.getBytes("UTF-8"));
                    output.getFD().sync();
                }
                report += "\n\nПолный отчёт сохранён: game-data/tod-model-diagnostics.txt";
            } catch (Exception error) {
                report = "Проверка моделей не выполнена: " + error.getMessage();
            }

            final String finalReport = report;
            runOnUiThread(() -> {
                modelScanButton.setEnabled(true);
                status.setText("Проверка моделей завершена. Отчёт готов.");
                TextView text = new TextView(this);
                text.setText(finalReport);
                text.setTextIsSelectable(true);
                text.setTextSize(12);
                text.setPadding(dp(12), dp(8), dp(12), dp(8));
                ScrollView scroll = new ScrollView(this);
                scroll.addView(text);
                new AlertDialog.Builder(this)
                        .setTitle("Модели из blocks.naz")
                        .setView(scroll)
                        .setPositiveButton("Закрыть", null)
                        .setNeutralButton("Скопировать отчёт", (dialog, which) -> {
                            ClipboardManager clipboard = (ClipboardManager)
                                    getSystemService(CLIPBOARD_SERVICE);
                            clipboard.setPrimaryClip(ClipData.newPlainText(
                                    "TOD model diagnostics", finalReport));
                            Toast.makeText(this,
                                    "Отчёт скопирован. Вставьте его сюда в чат.",
                                    Toast.LENGTH_LONG).show();
                        })
                        .show();
            });
        });
    }

    private void searchAndExtractIntroBik() {
        if (!nativeLoaded) {
            status.setText("Native library is not loaded.");
            return;
        }
        movieSearchButton.setEnabled(false);
        status.setText("Поиск оригинального вступления и Bink payload внутри blocks.naz...");
        ioExecutor.execute(() -> {
            try {
                File directory = new File(getFilesDir(), "game-data");
                String catalog = nativeValidateNaz(directory.getAbsolutePath());
                if (catalog == null || catalog.trim().isEmpty()) {
                    throw new Exception("Native resource scan returned an empty report");
                }

                ArrayList<String> candidates = new ArrayList<>();
                ArrayList<String> labels = new ArrayList<>();
                for (String line : catalog.split("\\r?\n")) {
                    if (!line.startsWith("NAZ FILE | ")) continue;
                    String item = line.substring("NAZ FILE | ".length());
                    int sizeAt = item.lastIndexOf(" | size=");
                    if (sizeAt < 0) continue;
                    String path = item.substring(0, sizeAt).trim();
                    String lower = path.toLowerCase(Locale.US);
                    if (lower.endsWith("/intro_vignette_pc_lores.bik")
                            || lower.equals("intro_vignette_pc_lores.bik")) {
                        candidates.add(path);
                        labels.add(path + item.substring(sizeAt));
                    }
                }

                int scanStart = catalog.indexOf("BINK PAYLOAD SIGNATURE SCAN (");
                String scanReport;
                if (scanStart >= 0) {
                    scanReport = catalog.substring(scanStart);
                    if (scanReport.length() > 18000) {
                        scanReport = scanReport.substring(0, 18000)
                                + "\n[REPORT TRUNCATED AT 18000 CHARACTERS]";
                    }
                } else {
                    scanReport = "BINK PAYLOAD SIGNATURE SCAN SECTION MISSING.\n"
                            + "The installed native library did not return the expected "
                            + "scanner section.\n"
                            + "Native report header:\n"
                            + catalog.substring(0, Math.min(catalog.length(), 3000));
                }

                File scanReportFile = new File(directory, "tod-bink-payload-scan.txt");
                try (FileOutputStream output = new FileOutputStream(scanReportFile, false)) {
                    output.write(scanReport.getBytes("UTF-8"));
                    output.getFD().sync();
                } catch (Exception saveError) {
                    scanReport += "\n[REPORT SAVE FAILED: " + saveError.getMessage() + "]";
                }

                final String finalScanReport = scanReport;
                final boolean introFound = !candidates.isEmpty();
                final String[] paths = candidates.toArray(new String[0]);
                final String[] names = labels.toArray(new String[0]);
                runOnUiThread(() -> {
                    movieSearchButton.setEnabled(true);
                    status.setText(introFound
                            ? "Найден отдельный файл вступления. Результат сканирования Bink сохранён."
                            : "Отдельный BIK-файл не найден. Ниже — фактический результат сканирования MAIN payload.");
                    TextView text = new TextView(this);
                    text.setText(finalScanReport);
                    text.setTextIsSelectable(true);
                    text.setTextSize(12);
                    text.setPadding(dp(12), dp(8), dp(12), dp(8));
                    ScrollView scroll = new ScrollView(this);
                    scroll.addView(text);
                    AlertDialog.Builder dialog = new AlertDialog.Builder(this)
                            .setTitle("Bink scan — blocks.naz")
                            .setView(scroll)
                            .setPositiveButton("Закрыть", null);
                    if (introFound) {
                        dialog.setNeutralButton("Извлечь вступление", (d, which) -> {
                            new AlertDialog.Builder(this)
                                    .setTitle("Найдено оригинальное вступление")
                                    .setItems(names, (choiceDialog, selected) ->
                                            extractIntroBik(paths[selected]))
                                    .setNegativeButton("Отмена", null)
                                    .show();
                        });
                    }
                    dialog.show();
                    showDiagnosticsOnError();
                });
            } catch (Exception error) {
                final String message = "Поиск BIK не выполнен: " + error.getMessage();
                runOnUiThread(() -> {
                    movieSearchButton.setEnabled(true);
                    status.setText(message);
                    showDiagnosticsOnError();
                });
            }
        });
    }

    private void extractIntroBik(String entryPath) {
        movieSearchButton.setEnabled(false);
        status.setText("Извлечение оригинального вступления из blocks.naz...");
        ioExecutor.execute(() -> {
            String message;
            File directory = new File(getFilesDir(), "game-data");
            File cutsceneDirectory = new File(directory, "cutscene");
            File output = new File(cutsceneDirectory, "intro_vignette_pc_lores.bik");
            try {
                if (!cutsceneDirectory.isDirectory() && !cutsceneDirectory.mkdirs()) {
                    throw new Exception("Cannot create cutscene directory");
                }
                String result = nativeExtractNazEntry(
                        directory.getAbsolutePath(), entryPath, output.getAbsolutePath());
                if (result == null || !result.startsWith("BIK extracted successfully:")) {
                    throw new Exception(result == null ? "Native extractor returned no result" : result);
                }
                message = result + "\nSaved as game-data/cutscene/intro_vignette_pc_lores.bik"
                        + "\nThe next renderer start can attempt playback; device playback is not yet verified.";
            } catch (Exception error) {
                message = "Извлечение BIK не выполнено: " + error.getMessage();
            }
            final String finalMessage = message;
            runOnUiThread(() -> {
                movieSearchButton.setEnabled(true);
                status.setText(finalMessage);
                showDiagnosticsOnError();
            });
        });
    }

    private void scanResourceCatalogInBackground(File directory) {
        if (!nativeLoaded || directory == null) return;

        status.append("\nПервый кадр запущен. Каталог ресурсов сканируется в фоне...");
        mainHandler.postDelayed(() -> ioExecutor.execute(() -> {
            String result;
            File temporary = new File(directory, "tod-resource-catalog.txt.part");
            File destination = new File(directory, "tod-resource-catalog.txt");
            try {
                String catalog = nativeValidateNaz(directory.getAbsolutePath());
                if (catalog == null || catalog.trim().isEmpty()) {
                    throw new Exception("Native resource scan returned an empty report");
                }
                try (FileOutputStream output = new FileOutputStream(temporary, false)) {
                    output.write(catalog.getBytes("UTF-8"));
                    output.getFD().sync();
                }
                if (destination.exists() && !destination.delete()) {
                    throw new Exception("Cannot replace previous resource catalog");
                }
                if (!temporary.renameTo(destination)) {
                    throw new Exception("Cannot finalize resource catalog");
                }
                int newline = catalog.indexOf('\n');
                result = "Каталог ресурсов готов: "
                        + (newline > 0 ? catalog.substring(0, newline) : catalog)
                        + ". Отчёт включает типы MAIN, имена fragment/movie/cutscene и ограниченные образцы fragment.";
            } catch (Exception error) {
                temporary.delete();
                result = "Сканирование ресурсов не удалось: " + error.getMessage();
            }
            final String message = result;
            runOnUiThread(() -> status.append("\n" + message));
        }), 1500);
    }

    private void startRenderer(File directory) {
        if (!nativeLoaded) {
            status.setText("Native library is not loaded.");
            showDiagnosticsOnError();
            return;
        }

        mainHandler.removeCallbacks(rendererStatusPoll);
        mainHandler.removeCallbacks(surfaceAttachRetry);
        if (nativeHandle != 0) {
            nativeDestroy(nativeHandle);
            nativeHandle = 0;
        }

        rendererStatus.setText("Renderer: STARTING");
        ramPreviewEnabled = false;
        originalAnimationEnabled = false;
        ramButton.setText("Загрузить Рама");
        animationButton.setText("Анимация Рама");
        animationButton.setEnabled(false);

        nativeHandle = nativeCreate(directory.getAbsolutePath());

        if (nativeHandle == 0) {
            rendererStatus.setText("Renderer: CREATION_FAILED");
            status.append("\nRenderer creation failed.");
            showDiagnosticsOnError();
            return;
        }

        nativeSetLoadTest(nativeHandle, loadTestEnabled);
        attachedSurface = null;
        surfaceRetryCount = 0;
        nativeSetResumed(nativeHandle, resumed && !userPaused);
        if (surfaceWidth <= 0 || surfaceHeight <= 0) {
            surfaceWidth = surfaceView.getWidth();
            surfaceHeight = surfaceView.getHeight();
        }
        recordSurfaceEvent("Renderer start: resumed=" + resumed
                + ", view=" + surfaceView.getWidth() + "x" + surfaceView.getHeight()
                + ", surfaceSize=" + surfaceWidth + "x" + surfaceHeight);
        attachSurface();
        if (!surfaceAvailable) {
            mainHandler.removeCallbacks(surfaceAttachRetry);
            mainHandler.postDelayed(surfaceAttachRetry, 250);
        }
        mainHandler.post(rendererStatusPoll);
    }

    private void attachSurface() {
        if (nativeHandle == 0) return;

        Surface surface = surfaceView.getHolder().getSurface();
        if (surface == null || !surface.isValid()) {
            if (surfaceRetryCount == 0) {
                recordSurfaceEvent("Waiting for a valid Android Surface.");
            }
            mainHandler.removeCallbacks(surfaceAttachRetry);
            mainHandler.postDelayed(surfaceAttachRetry, 250);
            return;
        }

        surfaceAvailable = true;
        if (attachedSurface != surface) {
            recordSurfaceEvent("ATTACH_ATTEMPT: valid Surface; calling nativeSetSurface.");
            boolean attached = nativeSetSurface(nativeHandle, surface);
            recordSurfaceEvent("ATTACH_RESULT: nativeSetSurface=" + attached);
            if (!attached) {
                recordSurfaceEvent("Native Surface acquisition failed; retrying.");
                mainHandler.removeCallbacks(surfaceAttachRetry);
                mainHandler.postDelayed(surfaceAttachRetry, 250);
                return;
            }
            attachedSurface = surface;
            recordSurfaceEvent("Native Surface attached.");
        } else {
            recordSurfaceEvent("ATTACH_SKIPPED: Surface object already attached.");
        }
        if (surfaceWidth <= 0 || surfaceHeight <= 0) {
            surfaceWidth = surfaceView.getWidth();
            surfaceHeight = surfaceView.getHeight();
        }
        if (surfaceWidth > 0 && surfaceHeight > 0) {
            nativeResize(nativeHandle, surfaceWidth, surfaceHeight);
            recordSurfaceEvent("Native resize sent: " + surfaceWidth + "x" + surfaceHeight + ".");
        } else {
            recordSurfaceEvent("Native resize deferred: view has zero size.");
        }
        surfaceRetryCount = 0;
        mainHandler.removeCallbacks(surfaceAttachRetry);
    }

    private void recordSurfaceEvent(String message) {
        String event = System.currentTimeMillis() + " JAVA: " + message;
        if (status != null) {
            status.append("\n" + message);
        }
        // Persist Android lifecycle events beside the native renderer log.
        // This lets one exported report show both sides of Surface ownership.
        try {
            File directory = new File(getFilesDir(), "game-data");
            if (!directory.isDirectory()) directory.mkdirs();
            File logFile = new File(directory, "tod-diagnostics.log");
            try (FileOutputStream output = new FileOutputStream(logFile, true)) {
                output.write((event + "\n---\n").getBytes("UTF-8"));
                output.flush();
            }
        } catch (Exception error) {
            android.util.Log.w("TodActivity",
                    "Could not append lifecycle diagnostics", error);
        }
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        recordSurfaceEvent("CALLBACK surfaceCreated.");
        surfaceAvailable = true;
        surfaceRetryCount = 0;
        attachedSurface = null;
        Surface created = holder.getSurface();
        recordSurfaceEvent("Android Surface created: valid="
                + (created != null && created.isValid()) + ".");
        // Never call JNI/EGL synchronously from SurfaceHolder callbacks.
        // Defer attachment until Android has returned from surfaceCreated and
        // the new Surface is fully published to the view.
        recordSurfaceEvent("Surface attach queued after surfaceCreated.");
        if (nativeHandle != 0) {
            mainHandler.removeCallbacks(surfaceAttachRetry);
            surfaceRetryCount = 0;
            mainHandler.postDelayed(surfaceAttachRetry, 100);
        }
    }

    @Override
    public void surfaceChanged(
            SurfaceHolder holder, int format, int width, int height) {
        recordSurfaceEvent("CALLBACK surfaceChanged: " + width + "x" + height + ".");
        surfaceWidth = width;
        surfaceHeight = height;
        Surface current = holder.getSurface();
        surfaceAvailable = current != null && current.isValid();
        recordSurfaceEvent("Surface changed: " + width + "x" + height
                + ", valid=" + surfaceAvailable + ".");
        if (nativeHandle != 0) {
            // Defer JNI/EGL work until after Android completes this callback.
            mainHandler.removeCallbacks(surfaceAttachRetry);
            surfaceRetryCount = 0;
            mainHandler.post(() -> {
                if (resumed && nativeHandle != 0) attachSurface();
            });
            mainHandler.postDelayed(surfaceAttachRetry, 100);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        recordSurfaceEvent("CALLBACK surfaceDestroyed.");
        surfaceAvailable = false;
        attachedSurface = null;
        recordSurfaceEvent("Android Surface destroyed.");
        if (nativeHandle != 0) {
            nativeSetSurface(nativeHandle, null);
            // Surface recreation may happen after onResume. Keep retrying instead
            // of cancelling the only pending attempt during lifecycle callbacks.
            surfaceRetryCount = 0;
            mainHandler.removeCallbacks(surfaceAttachRetry);
            mainHandler.postDelayed(surfaceAttachRetry, 250);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        recordSurfaceEvent("CALLBACK onResume; nativeHandle=" + nativeHandle + ".");
        if (nativeHandle != 0) {
            nativeSetResumed(nativeHandle, !userPaused);
            // Do not assume SurfaceHolder has recreated its native Surface yet.
            // Retry after the view has completed the resume/layout transition.
            surfaceRetryCount = 0;
            mainHandler.removeCallbacks(surfaceAttachRetry);
            mainHandler.post(() -> {
                if (resumed && nativeHandle != 0) attachSurface();
            });
            mainHandler.postDelayed(surfaceAttachRetry, 100);
            attachSurface();
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        recordSurfaceEvent("CALLBACK windowFocus=" + hasFocus + ".");
        if (hasFocus && resumed && nativeHandle != 0) {
            surfaceRetryCount = 0;
            mainHandler.removeCallbacks(surfaceAttachRetry);
            mainHandler.postDelayed(surfaceAttachRetry, 100);
            attachSurface();
        }
    }

    @Override
    protected void onPause() {
        recordSurfaceEvent("CALLBACK onPause; nativeHandle=" + nativeHandle + ".");
        resumed = false;
        if (nativeHandle != 0) {
            nativeSetResumed(nativeHandle, false);
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        mainHandler.removeCallbacks(rendererStatusPoll);
        if (nativeHandle != 0) {
            nativeDestroy(nativeHandle);
            nativeHandle = 0;
        }
        ioExecutor.shutdownNow();
        super.onDestroy();
    }
}
