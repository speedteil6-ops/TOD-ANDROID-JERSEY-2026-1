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
        test.setText("TOD diagnostic test");
        test.setTextColor(0xffffffff);
        test.setTextSize(20);
        test.setGravity(Gravity.CENTER);
        test.setBackgroundColor(0xff000000);

        setContentView(test);
    }
}
