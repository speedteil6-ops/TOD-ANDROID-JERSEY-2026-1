package dev.todjersey.android;

import android.app.Activity;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.TextView;
import java.io.File;

public final class MainActivity extends Activity {

    private static native String nativeValidateNaz(String directory);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        TextView test = new TextView(this);
        test.setTextColor(0xffffffff);
        test.setTextSize(18);
        test.setGravity(Gravity.CENTER);
        test.setPadding(24, 24, 24, 24);
        test.setBackgroundColor(0xff000000);

        try {
            System.loadLibrary("tod_android");

            File gameData = new File(getFilesDir(), "game-data");
            if (!gameData.exists()) {
                gameData.mkdirs();
            }

            String result = nativeValidateNaz(gameData.getAbsolutePath());
            test.setText("JNI TEST\n\n" + result);

        } catch (UnsatisfiedLinkError error) {
            test.setText("JNI ERROR:\n" + error.getMessage());
        } catch (Exception error) {
            test.setText("ERROR:\n" + error.getMessage());
        }

        setContentView(test);
    }
}
