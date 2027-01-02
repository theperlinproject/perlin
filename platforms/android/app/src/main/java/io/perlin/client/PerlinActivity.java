package io.perlin.client;

import android.app.Dialog;
import android.app.PendingIntent;
import android.database.Cursor;
import android.provider.OpenableColumns;
import android.graphics.Color;
import android.net.Uri;
import android.view.Gravity;
import android.webkit.CookieManager;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.WindowInsets;
import android.widget.FrameLayout;
import android.view.WindowManager;

import org.libsdl.app.PerlinTextField;
import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;

public class PerlinActivity extends SDLActivity {
    private final GameSignals gameSignals = new GameSignals();
    private volatile float keyboardFraction = 0f;
    private int keyboardHeight = 0;

    private final ExportScreen exportScreen = new ExportScreen(this);
    private final MediaGallery gallery = new MediaGallery(this);
    private final ScreenRate screenRate = new ScreenRate(this);

    // The native side calls these four by name, all with the same parameters.
    public boolean showExportProgress(String text, int permille) {
        exportScreen.show(text, permille);
        return true;
    }

    public boolean takeExportCancel(String unused, int alsoUnused) {
        return exportScreen.takeCancel();
    }

    public boolean publishMedia(String path, int unused) {
        return gallery.publish(path);
    }

    public boolean showMedia(String path, int unused) {
        gallery.show(path);
        return true;
    }

    // JNI entry point called by the SDL client thread.
    public int[] perlinGameUpdate(int phase) {
        return gameSignals.update(this, phase);
    }

    // The part of the picture that the on-screen keyboard covers (0..1). Read on the thread of the game.
    public float perlinKeyboardHeightFraction() {
        return keyboardFraction;
    }

    @Override
    protected void onPause() {
        gameSignals.pause(this);
        super.onPause();
    }

    private final CapturedMouse capturedMouse = new CapturedMouse();
    private final TouchTimes touchTimes = new TouchTimes();
    static volatile boolean alive = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        File data = PerlinStorage.chosenDir(this);
        try {
            Os.setenv("PERLIN_DATA_DIR", data.getAbsolutePath(), true);
            if (new File(data, "profile.txt").exists()) {
                Os.setenv("PERLIN_PROFILE", "1", true);
                Os.setenv("PERLIN_FRAME_STATS", "10", true);
            }
        } catch (ErrnoException e) {
            Log.w("Perlin", "could not set the data directory", e);
        }
        alive = true;
        data.mkdirs();
        try { new File(data, ".nomedia").createNewFile(); }
        catch (java.io.IOException e) { Log.w("Perlin", "could not create media exclusion marker", e); }
        super.onCreate(savedInstanceState);
        PerlinTextField.install(this);
        if (mSurface != null) {
            mSurface.setOnCapturedPointerListener((view, event) -> capturedMouse.forward(event));
            mSurface.getHolder().addCallback(new SurfaceHolder.Callback() {
                @Override
                public void surfaceCreated(SurfaceHolder holder) {
                    screenRate.ask(holder.getSurface());
                }

                @Override
                public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
                    screenRate.ask(holder.getSurface());
                }

                @Override
                public void surfaceDestroyed(SurfaceHolder holder) {}
            });
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        screenRate.prefer();
        installKeyboardResize();
        handleInstallStatus(getIntent());
    }

    // The native side calls this by name.
    public String screenRate() {
        return mSurface == null ? "" : screenRate.report(mSurface, mSurface.getHolder().getSurface());
    }

    @Override
    protected void onResume() {
        gameSignals.resume(this);
        super.onResume();
        if (mSurface != null) screenRate.ask(mSurface.getHolder().getSurface());
        // Some phones revert to their default display mode after leaving the
        // game for the device-code browser. Reapply the selected game mode.
        screenRate.prefer();
    }

    // Some phones shrink the picture above the keyboard as well. Only what the keyboard still covers counts, or the
    // chat would be lifted twice.
    private void measureKeyboard(View decor, ViewGroup content) {
        View picture = content != null && content.getChildCount() > 0 ? content.getChildAt(0) : content;
        if (picture == null || picture.getHeight() <= 0) {
            keyboardFraction = 0f;
            return;
        }
        int[] place = new int[2];
        picture.getLocationInWindow(place);
        int covered = place[1] + picture.getHeight() - (decor.getHeight() - keyboardHeight);
        keyboardFraction = keyboardHeight > 0
                ? Math.max(0f, Math.min(0.9f, (float) covered / picture.getHeight())) : 0f;
    }

    private void installKeyboardResize() {
        final View decor = getWindow().getDecorView();
        final ViewGroup content = (ViewGroup) findViewById(android.R.id.content);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            decor.setOnApplyWindowInsetsListener((v, insets) -> {
                keyboardHeight = insets.getInsets(WindowInsets.Type.ime()).bottom;
                measureKeyboard(decor, content);
                return v.onApplyWindowInsets(insets);
            });
        }
        decor.getViewTreeObserver().addOnGlobalLayoutListener(new ViewTreeObserver.OnGlobalLayoutListener() {
            private final int[] location = new int[2];
            private final Rect visible = new Rect();

            @Override
            public void onGlobalLayout() {
                if (content == null || content.getChildCount() == 0)
                    return;
                View child = content.getChildAt(0);
                if (!(child.getLayoutParams() instanceof FrameLayout.LayoutParams))
                    return;
                FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) child.getLayoutParams();
                decor.getWindowVisibleDisplayFrame(visible);
                // The visible frame uses screen coordinates, even in a floating window.
                content.getLocationOnScreen(location);
                int height = content.getHeight();
                int available = visible.bottom - location[1];
                boolean keyboard = available > 0 && height - available > height / 5;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    measureKeyboard(decor, content);
                } else {
                    int covered = keyboard ? Math.max(0, child.getHeight() - available) : 0;
                    keyboardFraction =
                            height > 0 ? Math.max(0f, Math.min(0.9f, (float) covered / height)) : 0f;
                }
                int want = keyboard ? available : ViewGroup.LayoutParams.MATCH_PARENT;
                if (lp.height != want) {
                    lp.height = want;
                    child.setLayoutParams(lp);
                }
            }
        });
    }

    @Override
    public void onPointerCaptureChanged(boolean hasCapture) {
        if (!hasCapture)
            capturedMouse.release();
        super.onPointerCaptureChanged(hasCapture);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // The Quest controller's back button also reports a mouse source and belongs to SDL.
        if (mSurface != null && !isVRHeadset() && capturedMouse.forwardKey(event))
            return true;
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (mSurface != null) {
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN)
                mSurface.requestUnbufferedDispatch(event);
            touchTimes.pass(event, mSurface);
            capturedMouse.observe(event);
        }
        return super.dispatchTouchEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (mSurface != null)
            capturedMouse.observe(event);
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus && mSurface != null)
            capturedMouse.releaseSideButtons();
        if (hasFocus) {
            if (mSurface != null)
                screenRate.ask(mSurface.getHolder().getSurface());
            screenRate.prefer();
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }

    // A DocumentsProvider URI can end in an opaque id, even for a named file.
    public String documentName(String uri) {
        try (Cursor cursor = getContentResolver().query(Uri.parse(uri),
                new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                String name = cursor.getString(0);
                if (name != null) return name;
            }
        } catch (RuntimeException e) {
            Log.w("Perlin", "Document provider did not supply a display name", e);
        }
        return "";
    }

    private Dialog eula;

    @Override
    protected void messageboxCreateAndShow(Bundle args) {
        int[] ids = args.getIntArray("buttonIds");
        String[] labels = args.getStringArray("buttonTexts");
        if (!"Minecraft EULA".equals(args.getString("title")) || ids == null || ids.length != 2
                || labels == null || labels.length != 2) {
            super.messageboxCreateAndShow(args);
            return;
        }

        // SDL waits for dismissal on the game thread. Only an explicit choice accepts the EULA.
        Dialog dialog = new Dialog(this, android.R.style.Theme_DeviceDefault_NoActionBar_Fullscreen);
        dialog.setContentView(R.layout.eula_dialog);
        View content = dialog.findViewById(R.id.eula_content);
        if (getResources().getConfiguration().isScreenRound()) {
            // Keep the text and both touch targets inside an inscribed square.
            content.addOnLayoutChangeListener((v, l, t, r, b, oldL, oldT, oldR, oldB) -> {
                int inset = (int) Math.ceil(Math.min(r - l, b - t) * 0.15);
                v.setPadding(inset, inset, inset, inset);
            });
        }
        TextView title = dialog.findViewById(R.id.eula_title);
        TextView message = dialog.findViewById(R.id.eula_message);
        title.setText(args.getString("title"));
        message.setText(args.getString("message"));
        Button[] buttons = {dialog.findViewById(R.id.eula_first), dialog.findViewById(R.id.eula_second)};
        for (int i = 0; i < buttons.length; ++i) {
            int choice = ids[i];
            buttons[i].setText(labels[i]);
            buttons[i].setOnClickListener(v -> {
                messageboxSelection[0] = choice;
                dialog.dismiss();
            });
        }
        // Keep SDL's return and escape defaults for devices with a keyboard.
        int[] flags = args.getIntArray("buttonFlags");
        if (flags != null && flags.length == buttons.length) {
            dialog.setOnKeyListener((ignored, code, event) -> {
                int flag = code == KeyEvent.KEYCODE_ENTER ? 1 : code == KeyEvent.KEYCODE_ESCAPE ? 2 : 0;
                for (int i = 0; i < flags.length; ++i) {
                    if ((flags[i] & flag) == 0) continue;
                    if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled())
                        buttons[i].performClick();
                    return true;
                }
                return false;
            });
        }
        dialog.setOnDismissListener(ignored -> {
            eula = null;
            synchronized (messageboxSelection) {
                messageboxSelection.notifyAll();
            }
        });
        eula = dialog;
        dialog.show();
    }

    private Dialog signIn;

    public boolean showSignIn(final String url) {
        // Device-code authentication is completed by the native polling thread.
        // Microsoft's login pages can refuse embedded WebViews; using the
        // system browser also retains the user's existing Microsoft session.
        // The native SDL bridge already copies the verification code.
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Toast.makeText(PerlinActivity.this,
                        "After signing in, return to Perlin to finish setup.", Toast.LENGTH_LONG).show();
                if (!openBrowser(url)) {
                    // Preserve a fallback for devices without a browser app.
                    try {
                        openSignIn(url);
                    } catch (Throwable t) {
                        Log.e("Perlin", "cannot open Microsoft sign-in", t);
                    }
                }
            }
        });
        return true;
    }

    public boolean closeSignIn() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (signIn != null) {
                    try {
                        signIn.dismiss();
                    } catch (Throwable ignored) {
                    }
                    signIn = null;
                }
            }
        });
        return true;
    }

    private boolean openBrowser(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url))
                    .addCategory(Intent.CATEGORY_BROWSABLE));
            return true;
        } catch (Throwable t) {
            Log.w("Perlin", "no browser for sign-in", t);
            return false;
        }
    }

    private void openSignIn(final String url) {
        if (signIn != null) {
            try {
                signIn.dismiss();
            } catch (Throwable ignored) {
            }
        }
        final Dialog dialog = new Dialog(this, android.R.style.Theme_DeviceDefault_NoActionBar_Fullscreen);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(32, 32, 32));
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        int pad = (int) (8 * getResources().getDisplayMetrics().density);
        bar.setPadding(pad, pad / 2, pad, pad / 2);
        TextView title = new TextView(this);
        title.setText("Sign in to Microsoft. Perlin returns here when you finish.");
        title.setTextColor(Color.WHITE);
        bar.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        Button browser = new Button(this);
        browser.setText("Use browser");
        browser.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                dialog.dismiss();
                openBrowser(url);
            }
        });
        bar.addView(browser);
        Button close = new Button(this);
        close.setText("Close");
        close.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                dialog.dismiss();
            }
        });
        bar.addView(close);
        root.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        final WebView web = new WebView(this);
        WebSettings settings = web.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        CookieManager.getInstance().setAcceptCookie(true);
        CookieManager.getInstance().setAcceptThirdPartyCookies(web, true);
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                String scheme = request.getUrl().getScheme();
                if ("http".equals(scheme) || "https".equals(scheme))
                    return false;
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, request.getUrl()));
                } catch (Throwable ignored) {
                }
                return true;
            }
        });
        root.addView(web, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        dialog.setContentView(root);
        dialog.setOnDismissListener(new android.content.DialogInterface.OnDismissListener() {
            @Override
            public void onDismiss(android.content.DialogInterface d) {
                web.stopLoading();
                web.destroy();
                if (signIn == dialog)
                    signIn = null;
            }
        });
        signIn = dialog;
        web.loadUrl(url);
        dialog.show();
    }

    private static final String ACTION_INSTALLED = "io.perlin.client.UPDATE_STATUS";

    // Called on title actions only. Android owns the session after commit,
    // including across Activity recreation and while confirmation is pending.
    public boolean updatePending() {
        try {
            PackageInstaller installer = getPackageManager().getPackageInstaller();
            for (PackageInstaller.SessionInfo info : installer.getMySessions()) {
                if (info.isSealed() && getPackageName().equals(info.getAppPackageName())) {
                    Log.i("Perlin", "Waiting for APK installation session " + info.getSessionId());
                    return true;
                }
            }
        } catch (RuntimeException e) {
            Log.w("Perlin", "Cannot query APK installation sessions", e);
        }
        return false;
    }

    public boolean installApk(String path) {
        try {
            File apk = new File(path);
            PackageInstaller installer = getPackageManager().getPackageInstaller();
            PackageInstaller.SessionParams params =
                    new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
            params.setAppPackageName(getPackageName());
            int id = installer.createSession(params);
            try (PackageInstaller.Session session = installer.openSession(id)) {
                try (InputStream in = new FileInputStream(apk);
                     OutputStream out = session.openWrite("perlin.apk", 0, apk.length())) {
                    byte[] buffer = new byte[1 << 16];
                    int n;
                    while ((n = in.read(buffer)) > 0)
                        out.write(buffer, 0, n);
                    session.fsync(out);
                }
                Intent status = new Intent(this, PerlinActivity.class).setAction(ACTION_INSTALLED);
                int flags = PendingIntent.FLAG_UPDATE_CURRENT
                        | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
                PendingIntent pending = PendingIntent.getActivity(this, id, status, flags);
                Log.i("Perlin", "Submitting APK installation session " + id);
                session.commit(pending.getIntentSender());
            } catch (Exception failure) {
                try {
                    installer.abandonSession(id);
                } catch (RuntimeException ignored) {
                    // The installer may already have discarded the session.
                }
                throw failure;
            }
            return true;
        } catch (Exception e) {
            Log.w("Perlin", "update install failed", e);
            return false;
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleInstallStatus(intent);
    }

    private void handleInstallStatus(Intent intent) {
        if (intent == null || !ACTION_INSTALLED.equals(intent.getAction()))
            return;
        int status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        int id = intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, -1);
        Log.i("Perlin", "APK installation session " + id + " status " + status);
        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent confirm = intent.getParcelableExtra(Intent.EXTRA_INTENT);
            if (confirm != null) {
                confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                try {
                    startActivity(confirm);
                    return;
                } catch (RuntimeException e) {
                    Log.w("Perlin", "cannot open install confirmation", e);
                }
            }
            // Without a confirmation UI the pending session cannot make progress.
            if (id >= 0) {
                try {
                    getPackageManager().getPackageInstaller().abandonSession(id);
                } catch (RuntimeException e) {
                    Log.w("Perlin", "cannot abandon unconfirmed APK session", e);
                }
            }
        } else if (status != PackageInstaller.STATUS_SUCCESS) {
            Log.w("Perlin", "update not installed: " + intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
        }
    }

    @Override
    protected void onDestroy() {
        alive = false;
        if (eula != null) eula.dismiss();
        if (signIn != null) signIn.dismiss();
        super.onDestroy();
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "main"};
    }

    @Override
    protected String[] getArguments() {
        return new String[0];
    }
}
