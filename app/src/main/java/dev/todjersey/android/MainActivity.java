package dev.todjersey.android;

import android.app.Activity;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.TextView;

public final class MainActivity extends Activity {

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        TextView test = new TextView(this);
        test.setTextColor(0xffffffff);
        test.setTextSize(20);
        test.setGravity(Gravity.CENTER);
        test.setBackgroundColor(0xff000000);

        try {
            System.loadLibrary("tod_android");
            test.setText("TOD native library loaded OK");
        } catch (UnsatisfiedLinkError error) {
            test.setText("Native library load failed:\n" + error.getMessage());
        } catch (Exception error) {
            test.setText("Native loading error:\n" + error.getMessage());
        }

        setContentView(test);
    }
}
