package dev.todjersey.android;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.graphics.PixelFormat;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.os.Build;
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
    static {
        System.loadLibrary("tod_android");
    }

    // Activity and SurfaceHolder callbacks are delivered on the main thread.
    private long nativeHandle;
    private SurfaceHolder surfaceHolder;
    private TextView status;
    private Button importButton;
    private final ExecutorService ioExecutor = Executors.newSingleThreadExecutor();
    private static final int PICK_NAZ = 4102;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        enterImmersiveMode();

        File gameData = new File(getFilesDir(), "game-data");
        if (!gameData.isDirectory() && !gameData.mkdirs() && !gameData.isDirectory()) {
            Log.e("TodActivity", "Could not create the game-data directory");
        }
        copyBundledSharedMain(gameData);
        nativeHandle = nativeCreate(gameData.getAbsolutePath());

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(0xff000000);
        int padding = Math.round(12 * getResources().getDisplayMetrics().density);

        TextView label = new TextView(this);
        label.setText(nativeHandle == 0 ? R.string.native_start_error : R.string.startup_label);
        label.setTextColor(0xffecf0db);
        label.setBackgroundColor(0xdd0e1513);
        label.setPadding(padding, padding, padding, padding);

        LinearLayout tools = new LinearLayout(this);
        tools.setOrientation(LinearLayout.VERTICAL);
        tools.setPadding(padding, padding, padding, padding);
        tools.setBackgroundColor(0xdd0e1513);
        importButton = new Button(this);
        importButton.setText("Import blocks.naz (full demo data)");
        importButton.setOnClickListener(v -> chooseNaz());
        tools.addView(importButton);
        status = new TextView(this);
        status.setTextColor(0xffecf0db);
        status.setText("Long-press the image to show data tools");
        tools.addView(status);
        tools.setVisibility(View.GONE);

        if (nativeHandle != 0) {
            SurfaceView surfaceView = new SurfaceView(this);
            surfaceHolder = surfaceView.getHolder();
            surfaceHolder.setFormat(PixelFormat.RGBA_8888);
            surfaceHolder.addCallback(this);
            surfaceView.setOnLongClickListener(v -> {
                tools.setVisibility(tools.getVisibility() == View.VISIBLE ? View.GONE : View.VISIBLE);
                return true;
            });
            root.addView(surfaceView, new FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        } else {
            root.addView(label, new FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                    Gravity.TOP | Gravity.CENTER_HORIZONTAL));
        }

        FrameLayout.LayoutParams toolsLayout = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM);
        root.addView(tools, toolsLayout);
        setContentView(root);
    }

    private void enterImmersiveMode() {
        Window window = getWindow();
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
        }
        if (Build.VERSION.SDK_INT >= 30) {
            android.view.WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {
                controller.hide(android.view.WindowInsets.Type.statusBars()
                        | android.view.WindowInsets.Type.navigationBars());
                controller.setSystemBarsBehavior(
                        android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            window.getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }
    }

    private void copyBundledSharedMain(File directory) {
        File temporary = new File(directory, "shared.main.part");
        File bundled = new File(directory, "shared.main");
        try (InputStream input = getAssets().open("shared.main");
             FileOutputStream output = new FileOutputStream(temporary, false)) {
            byte[] buffer = new byte[256 * 1024];
            int count;
            long copied = 0;
            while ((count = input.read(buffer)) != -1) {
                output.write(buffer, 0, count);
                copied += count;
            }
            output.getFD().sync();
            if (copied == 0) throw new IllegalStateException("Bundled shared.main is empty");
            if (bundled.exists() && !bundled.delete()) {
                throw new IllegalStateException("Cannot replace previous shared.main");
            }
            if (!temporary.renameTo(bundled)) {
                throw new IllegalStateException("Cannot finalize bundled shared.main copy");
            }
            Log.i("TodActivity", "Installed bundled shared.main: " + copied + " bytes");
        } catch (Exception error) {
            Log.e("TodActivity", "Could not install bundled shared.main", error);
            //noinspection ResultOfMethodCallIgnored
            temporary.delete();
        }
    }

    private void chooseNaz() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, PICK_NAZ);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != PICK_NAZ || resultCode != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        importButton.setEnabled(false);
        status.setText("Copying blocks.naz…");
        ioExecutor.execute(() -> {
            File directory = new File(getFilesDir(), "game-data");
            File temporary = new File(directory, "blocks.naz.part");
            File destination = new File(directory, "blocks.naz");
            String result;
            try {
                if (!directory.isDirectory() && !directory.mkdirs() && !directory.isDirectory()) {
                    throw new IllegalStateException("Cannot create game-data directory");
                }
                long copied = 0;
                try (InputStream input = getContentResolver().openInputStream(uri);
                     FileOutputStream output = new FileOutputStream(temporary, false)) {
                    if (input == null) throw new IllegalStateException("Cannot open selected file");
                    byte[] buffer = new byte[1024 * 1024];
                    int count;
                    while ((count = input.read(buffer)) != -1) {
                        output.write(buffer, 0, count);
                        copied += count;
                    }
                    output.getFD().sync();
                }
                if (copied == 0) throw new IllegalStateException("Selected file is empty");
                if (destination.exists() && !destination.delete()) {
                    throw new IllegalStateException("Cannot replace previous blocks.naz");
                }
                if (!temporary.renameTo(destination)) {
                    throw new IllegalStateException("Cannot finalize imported archive");
                }
                result = nativeValidateNaz(directory.getAbsolutePath());
                if (nativeHandle != 0) nativeReloadResources(nativeHandle);
            } catch (Exception error) {
                result = "Import failed: " + error.getMessage();
            } finally {
                //noinspection ResultOfMethodCallIgnored
                temporary.delete();
            }
            final String message = result;
            runOnUiThread(() -> {
                if (!isFinishing() && !isDestroyed() && status != null) {
                    status.setText(message);
                    if (importButton != null) importButton.setEnabled(true);
                }
            });
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        enterImmersiveMode();
        if (nativeHandle != 0) {
            nativeSetResumed(nativeHandle, true);
        }
    }

    @Override
    protected void onPause() {
        if (nativeHandle != 0) {
            nativeSetResumed(nativeHandle, false);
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
        if (handle != 0) {
            nativeDestroy(handle);
        }
        ioExecutor.shutdownNow();
        super.onDestroy();
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        if (nativeHandle != 0) {
            nativeSetSurface(nativeHandle, holder.getSurface());
        }
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (nativeHandle != 0) {
            nativeResize(nativeHandle, width, height);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        if (nativeHandle != 0) {
            nativeSetSurface(nativeHandle, null);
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
