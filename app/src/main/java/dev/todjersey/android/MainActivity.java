package dev.todjersey.android;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.graphics.PixelFormat;
import android.os.Bundle;
import android.os.Build;
import android.util.Log;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.widget.FrameLayout;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public final class MainActivity extends Activity implements SurfaceHolder.Callback {

    private static boolean nativeLibraryLoaded = false;
    private static String nativeLibraryError = "";

    static {
    nativeLibraryLoaded = false;
    nativeLibraryError = "Native loading disabled for diagnostic test";
    }
        try {
            System.loadLibrary("tod_android");
            nativeLibraryLoaded = true;
        } catch (Throwable error) {
            nativeLibraryError = error.toString();
            Log.e("TodActivity", "Native library load failed", error);
        }
    }

    private volatile long nativeHandle = 0;
    private SurfaceHolder surfaceHolder;
    private TextView status;
    private Button importButton;
    private boolean resumed = false;
    private boolean nativeStarted = false;

    private final ExecutorService ioExecutor =
            Executors.newSingleThreadExecutor();

    private static final int PICK_NAZ = 4102;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        enterImmersiveMode();

        File gameData = new File(getFilesDir(), "game-data");

        if (!gameData.isDirectory()) {
            gameData.mkdirs();
        }

        copyBundledSharedMain(gameData);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(0xff000000);

        int padding = Math.round(
                12 * getResources().getDisplayMetrics().density
        );

        LinearLayout tools = new LinearLayout(this);
        tools.setOrientation(LinearLayout.VERTICAL);
        tools.setPadding(padding, padding, padding, padding);
        tools.setBackgroundColor(0xdd0e1513);

        importButton = new Button(this);
        importButton.setText("Import blocks.naz");
        importButton.setOnClickListener(v -> chooseNaz());
        tools.addView(importButton);

        status = new TextView(this);
        status.setTextColor(0xffecf0db);
        status.setTextSize(14);
        status.setPadding(0, padding, 0, 0);

        if (!nativeLibraryLoaded) {
            status.setText("Native library error:\n" + nativeLibraryError);
        } else {
            status.setText("TOD Android starting...");
        }

        tools.addView(status);

        if (false) {
            SurfaceView surfaceView = new SurfaceView(this);
            surfaceHolder = surfaceView.getHolder();
            surfaceHolder.setFormat(PixelFormat.RGBA_8888);
            surfaceHolder.addCallback(this);

            surfaceView.setOnLongClickListener(v -> {
                tools.setVisibility(
                        tools.getVisibility() == View.VISIBLE
                                ? View.GONE : View.VISIBLE
                );
                return true;
            });

            root.addView(surfaceView,
                    new FrameLayout.LayoutParams(
                            FrameLayout.LayoutParams.MATCH_PARENT,
                            FrameLayout.LayoutParams.MATCH_PARENT
                    ));
        }

        FrameLayout.LayoutParams toolsLayout =
                new FrameLayout.LayoutParams(
                        FrameLayout.LayoutParams.MATCH_PARENT,
                        FrameLayout.LayoutParams.WRAP_CONTENT,
                        Gravity.BOTTOM
                );

        root.addView(tools, toolsLayout);
        setContentView(root);

        tools.setVisibility(
                nativeLibraryLoaded ? View.GONE : View.VISIBLE
        );
    }    private void enterImmersiveMode() {
        Window window = getWindow();

        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);

            android.view.WindowInsetsController controller =
                    window.getInsetsController();

            if (controller != null) {
                controller.hide(
                        android.view.WindowInsets.Type.statusBars()
                                | android.view.WindowInsets.Type.navigationBars()
                );

                controller.setSystemBarsBehavior(
                        android.view.WindowInsetsController
                                .BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                );
            }
        } else {
            window.getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
            );
        }
    }

    private void startNativeIfNeeded(SurfaceHolder holder) {
        if (!nativeLibraryLoaded || nativeStarted) {
            return;
        }

        try {
            File gameData = new File(getFilesDir(), "game-data");

            nativeHandle = nativeCreate(gameData.getAbsolutePath());

            if (nativeHandle == 0) {
                status.setText("Native engine could not start.");
                return;
            }

            nativeStarted = true;
            nativeSetSurface(nativeHandle, holder.getSurface());
            nativeSetResumed(nativeHandle, resumed);

            status.setText("TOD Android engine started.");
            Log.i("TodActivity", "Native engine started");

        } catch (Throwable error) {
            nativeHandle = 0;
            status.setText("Engine startup error:\n" + error);
            Log.e("TodActivity", "Engine startup failed", error);
        }
    }

    private void copyBundledSharedMain(File directory) {
        File temporary = new File(directory, "shared.main.part");
        File bundled = new File(directory, "shared.main");

        try (InputStream input = getAssets().open("shared.main");
             FileOutputStream output =
                     new FileOutputStream(temporary, false)) {

            byte[] buffer = new byte[256 * 1024];
            int count;
            long copied = 0;

            while ((count = input.read(buffer)) != -1) {
                output.write(buffer, 0, count);
                copied += count;
            }

            output.getFD().sync();

            if (copied == 0) {
                throw new IllegalStateException("Empty shared.main");
            }

            if (bundled.exists() && !bundled.delete()) {
                throw new IllegalStateException(
                        "Cannot replace shared.main"
                );
            }

            if (!temporary.renameTo(bundled)) {
                throw new IllegalStateException(
                        "Cannot finalize shared.main"
                );
            }

            Log.i("TodActivity",
                    "Installed shared.main: " + copied);

        } catch (Exception error) {
            Log.e("TodActivity",
                    "Could not install shared.main", error);
            temporary.delete();
        }
    }

    private void chooseNaz() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");

        startActivityForResult(intent, PICK_NAZ);
    }    @Override
    protected void onActivityResult(
            int requestCode,
            int resultCode,
            Intent data
    ) {
        super.onActivityResult(requestCode, resultCode, data);

        if (requestCode != PICK_NAZ
                || resultCode != RESULT_OK
                || data == null
                || data.getData() == null) {
            return;
        }

        if (!nativeLibraryLoaded) {
            status.setText("Native library is unavailable.");
            return;
        }

        Uri uri = data.getData();
        importButton.setEnabled(false);
        status.setText("Copying blocks.naz...");

        ioExecutor.execute(() -> {
            File directory = new File(getFilesDir(), "game-data");
            File temporary = new File(directory, "blocks.naz.part");
            File destination = new File(directory, "blocks.naz");

            String result;

            try {
                if (!directory.isDirectory()) {
                    directory.mkdirs();
                }

                long copied = 0;

                try (InputStream input =
                             getContentResolver().openInputStream(uri);
                     FileOutputStream output =
                             new FileOutputStream(temporary, false)) {

                    if (input == null) {
                        throw new IllegalStateException("Cannot open file");
                    }

                    byte[] buffer = new byte[1024 * 1024];
                    int count;

                    while ((count = input.read(buffer)) != -1) {
                        output.write(buffer, 0, count);
                        copied += count;
                    }

                    output.getFD().sync();
                }

                if (copied == 0) {
                    throw new IllegalStateException("Empty archive");
                }

                if (destination.exists() && !destination.delete()) {
                    throw new IllegalStateException("Cannot replace archive");
                }

                if (!temporary.renameTo(destination)) {
                    throw new IllegalStateException("Cannot finalize archive");
                }

                result = nativeValidateNaz(directory.getAbsolutePath());

                long handle = nativeHandle;
                if (handle != 0) {
                    nativeReloadResources(handle);
                }

            } catch (Exception error) {
                result = "Import failed: " + error;
                Log.e("TodActivity", result, error);
            } finally {
                temporary.delete();
            }

            final String message = result;

            runOnUiThread(() -> {
                if (!isFinishing() && !isDestroyed() && status != null) {
                    status.setText(message);

                    if (importButton != null) {
                        importButton.setEnabled(true);
                    }
                }
            });
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        enterImmersiveMode();

        long handle = nativeHandle;
        if (handle != 0 && nativeLibraryLoaded) {
            nativeSetResumed(handle, true);
        }
    }

    @Override
    protected void onPause() {
        resumed = false;

        long handle = nativeHandle;
        if (handle != 0 && nativeLibraryLoaded) {
            nativeSetResumed(handle, false);
        }

        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (surfaceHolder != null) {
            surfaceHolder.removeCallback(this);
            surfaceHolder = null;
        }

        long handle = nativeHandle;
        nativeHandle = 0;

        if (handle != 0 && nativeLibraryLoaded) {
            nativeDestroy(handle);
        }

        ioExecutor.shutdownNow();
        super.onDestroy();
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        // Native startup temporarily disabled for crash test.
    }

    @Override
    public void surfaceChanged(
            SurfaceHolder holder,
            int format,
            int width,
            int height
    ) {
        long handle = nativeHandle;
        if (handle != 0) {
            nativeResize(handle, width, height);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        long handle = nativeHandle;
        if (handle != 0) {
            nativeSetSurface(handle, null);
        }
    }

    private static native String nativeValidateNaz(String gameDataPath);
    private static native void nativeReloadResources(long handle);
    private static native long nativeCreate(String gameDataPath);
    private static native void nativeSetSurface(long handle, Surface surface);
    private static native void nativeResize(long handle, int width, int height);
    private static native void nativeSetResumed(long handle, boolean resumed);
    private static native void nativeDestroy(long handle);
}
