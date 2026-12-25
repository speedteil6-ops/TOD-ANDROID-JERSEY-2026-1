package dev.todjersey.android;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public final class MainActivity extends Activity {

    private static final int PICK_NAZ = 4102;

    private TextView status;
    private Button importButton;

    private final ExecutorService ioExecutor =
            Executors.newSingleThreadExecutor();

    private static native String nativeValidateNaz(String directory);
private static native String nativeValidateTextures(String directory);
    private static native String nativeValidateModels(String directory);
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER);
        root.setPadding(32, 32, 32, 32);
        root.setBackgroundColor(0xff000000);

        importButton = new Button(this);
        importButton.setText("Import blocks.naz");
        root.addView(importButton);

        status = new TextView(this);
        status.setTextColor(0xffffffff);
        status.setTextSize(17);
        status.setPadding(0, 24, 0, 0);
        status.setText("Native library loading...");

        root.addView(status);
        setContentView(root);

        try {
            System.loadLibrary("tod_android");
            status.setText("Native library loaded OK.\nSelect blocks.naz.");
        } catch (UnsatisfiedLinkError error) {
            status.setText("Native loading failed:\n" + error.getMessage());
            importButton.setEnabled(false);
        }

        importButton.setOnClickListener(v -> chooseNaz());
    }

    private void chooseNaz() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, PICK_NAZ);
    }

    @Override
    protected void onActivityResult(
            int requestCode,
            int resultCode,
            Intent data) {
        super.onActivityResult(requestCode, resultCode, data);

        if (requestCode != PICK_NAZ
                || resultCode != RESULT_OK
                || data == null
                || data.getData() == null) {
            return;
        }

        Uri uri = data.getData();
        importButton.setEnabled(false);
        status.setText("Copying blocks.naz...");

        ioExecutor.execute(() -> {
            String result;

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

                    byte[] buffer = new byte[1024 * 1024];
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

                if (destination.exists() && !destination.delete()) {
                    throw new Exception("Cannot replace old blocks.naz");
                }

                if (!temporary.renameTo(destination)) {
                    throw new Exception("Cannot finalize blocks.naz");
                }

                
            result = nativeValidateNaz(directory.getAbsolutePath())
                    + "\n\n"
                    + nativeValidateTextures(directory.getAbsolutePath())
                    + "\n\n"
                    + nativeValidateModels(directory.getAbsolutePath())
                    + "\nFile size: " + copied + " bytes";

            } catch (Exception error) {
                result = "Import failed:\n" + error.getMessage();
            } finally {
                temporary.delete();
            }

            final String message = result;

            runOnUiThread(() -> {
                status.setText(message);
                importButton.setEnabled(true);
            });
        });
    }

    @Override
    protected void onDestroy() {
        ioExecutor.shutdownNow();
        super.onDestroy();
    }
}
