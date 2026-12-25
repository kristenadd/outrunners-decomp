/*
 * Name:        OutRunnersActivity.java
 * Description: the game's activity: NativeActivity (ports/android/main.c runs the game) with the screen to itself,
 *              and the intent's extras for the C to read
 *
 * license:BSD-3-Clause
 */
package io.github.cheviman.outrunners;

import android.app.NativeActivity;
import android.os.Bundle;
import android.view.InputDevice;
import android.view.View;
import android.view.WindowManager;

public class OutRunnersActivity extends NativeActivity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_FULLSCREEN);
        hideSystemBars();
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused)
            hideSystemBars();
    }

    private void hideSystemBars() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
    }

    /** An extra of the intent that started the game, as a string (main.c's intent_option), or null */
    public String option(String name) {
        Object value = getIntent() != null && getIntent().getExtras() != null ? getIntent().getExtras().get(name) : null;
        return value != null ? value.toString() : null;
    }

    /** The name of the input device an event came from (main.c's device_ignored), or null */
    public String deviceName(int id) {
        InputDevice device = InputDevice.getDevice(id);
        return device != null ? device.getName() : null;
    }
}
