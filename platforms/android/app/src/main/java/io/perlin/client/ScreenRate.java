package io.perlin.client;

import android.app.Activity;
import android.os.Build;
import android.util.Log;
import android.view.Display;
import android.view.Surface;
import android.view.View;
import android.view.WindowManager;

import java.util.Locale;

// Asks for the fastest mode of the screen and tells the game how fast the screen really is.
final class ScreenRate {
    private static final int MOST_TRIES = 3;
    private static final float TOLERANCE = 5f;

    private final Activity activity;
    private volatile int tries;

    ScreenRate(Activity activity) {
        this.activity = activity;
    }

    private Display display() {
        return activity.getWindowManager().getDefaultDisplay();
    }

    private static Display.Mode fastest(Display display) {
        Display.Mode current = display.getMode();
        Display.Mode best = current;
        for (Display.Mode mode : display.getSupportedModes()) {
            if (mode.getPhysicalWidth() == current.getPhysicalWidth()
                    && mode.getPhysicalHeight() == current.getPhysicalHeight()
                    && mode.getRefreshRate() > best.getRefreshRate())
                best = mode;
        }
        return best;
    }

    // Since Android 15 a game gets 60 Hz, whatever the display mode, until its surface asks for more.
    void ask(Surface surface) {
        ask(surface, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
    }

    private void ask(Surface surface, int compatibility) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R || !surface.isValid())
            return;
        float rate = fastest(display()).getRefreshRate();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            surface.setFrameRate(rate, compatibility, Surface.CHANGE_FRAME_RATE_ALWAYS);
        else
            surface.setFrameRate(rate, compatibility);
        Log.i("Perlin", "requested frame rate " + rate + " Hz");
    }

    // Many 90/120 Hz panels keep an app at 60 Hz unless it asks for a faster mode at the same resolution.
    void prefer() {
        tries = 0;
        Display.Mode best = fastest(display());
        prefer(best.getModeId(), best.getRefreshRate());
    }

    private void prefer(int mode, float rate) {
        if (Build.VERSION.SDK_INT >= 35)
            activity.getWindow().setFrameRatePowerSavingsBalanced(false);
        WindowManager.LayoutParams params = activity.getWindow().getAttributes();
        if (params.preferredDisplayModeId == mode && params.preferredRefreshRate == rate)
            return;
        params.preferredDisplayModeId = mode;
        params.preferredRefreshRate = rate;
        activity.getWindow().setAttributes(params);
        Log.i("Perlin", "requested display refresh " + rate + " Hz");
    }

    // Some phones ignore one way of asking and follow another.
    private void askAgain(View view, Surface surface) {
        float rate = fastest(display()).getRefreshRate();
        switch (tries++) {
            case 0:
                prefer(0, rate);
                ask(surface);
                break;
            case 1:
                ask(surface, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
                break;
            default:
                if (Build.VERSION.SDK_INT >= 35)
                    view.setRequestedFrameRate(rate);
                Display.Mode best = fastest(display());
                prefer(best.getModeId(), best.getRefreshRate());
                ask(surface);
                break;
        }
    }

    // "60.0|screen runs at 60 Hz, ..." for the log, with "60.0 external|" on another screen than the
    // one of the phone. The game asks every two seconds.
    String report(View view, Surface surface) {
        Display display = display();
        Display.Mode current = display.getMode(), best = fastest(display);
        float now = display.getRefreshRate();
        if (now < best.getRefreshRate() - TOLERANCE && tries < MOST_TRIES && surface != null
                && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            activity.runOnUiThread(() -> {
                if (activity.hasWindowFocus() && surface.isValid() && tries < MOST_TRIES)
                    askAgain(view, surface);
            });
        StringBuilder text = new StringBuilder();
        text.append(String.format(Locale.ROOT, "%.1f%s|screen %d runs at %.0f Hz in mode %dx%d@%.0f, asked for %.0f Hz; modes:",
                now, display.getDisplayId() == Display.DEFAULT_DISPLAY ? "" : " external", display.getDisplayId(),
                now, current.getPhysicalWidth(), current.getPhysicalHeight(), current.getRefreshRate(),
                best.getRefreshRate()));
        for (Display.Mode mode : display.getSupportedModes())
            text.append(String.format(Locale.ROOT, " %dx%d@%.0f", mode.getPhysicalWidth(), mode.getPhysicalHeight(),
                    mode.getRefreshRate()));
        return text.toString();
    }
}
