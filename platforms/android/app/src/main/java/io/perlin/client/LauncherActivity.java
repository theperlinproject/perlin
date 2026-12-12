package io.perlin.client;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.util.Log;
import android.view.Gravity;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

public class LauncherActivity extends Activity {
    private static final int REQUEST_LEGACY = 1;
    private boolean waitingForSettings, started, migrating;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        proceed();
    }

    @Override protected void onResume() {
        super.onResume();
        if (waitingForSettings) {
            waitingForSettings = false;
            proceed();
        }
    }

    private void askMigration() {
        new AlertDialog.Builder(this).setTitle("Move existing Perlin data")
            .setMessage("Perlin now uses private app storage to keep game assets out of your gallery. " +
                        "Allow access once to migrate your old games/Perlin folder. New installations do not need this permission.")
            .setCancelable(false)
            .setPositiveButton("Migrate", (d, w) -> requestMigrationAccess())
            .setNegativeButton("Keep old files", (d, w) -> {
                PerlinStorage.prefs(this).edit().putBoolean(PerlinStorage.KEY_SKIP_SHARED, true).apply();
                proceed();
            }).show();
    }

    private void requestMigrationAccess() {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                waitingForSettings = true;
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                            Uri.parse("package:" + getPackageName())));
            } catch (Exception e) {
                waitingForSettings = false;
                Log.w("Perlin", "could not request migration access", e);
                askMigration();
            }
        } else {
            requestPermissions(new String[] {Manifest.permission.WRITE_EXTERNAL_STORAGE,
                    Manifest.permission.READ_EXTERNAL_STORAGE}, REQUEST_LEGACY);
        }
    }

    @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(code, permissions, results);
        if (code == REQUEST_LEGACY) proceed();
    }

    private void proceed() {
        if (started || migrating) return;
        if (PerlinActivity.alive) { launch(); return; }
        if (PerlinStorage.needsSharedPermission(this)) { askMigration(); return; }
        if (!PerlinStorage.needsMove(this)) {
            // Keep the old shared-path preference if the user chose not to migrate;
            // a later grant of storage access can still recover that folder.
            launch();
            return;
        }
        migrating = true;
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setGravity(Gravity.CENTER);
        layout.setPadding(64, 64, 64, 64);
        TextView label = new TextView(this);
        label.setText("Moving Perlin's files to private app storage...");
        label.setGravity(Gravity.CENTER);
        ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        layout.addView(label);
        layout.addView(bar, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT));
        setContentView(layout);
        new Thread(() -> {
            boolean ok;
            try {
                int[] lastProgress = {-1};
                PerlinStorage.migrate(this, (done, total) -> {
                    final int value = total > 0 ? (int) (done * 1000.0 / total) : 1000;
                    if (value != lastProgress[0]) {
                        lastProgress[0] = value;
                        runOnUiThread(() -> bar.setProgress(value));
                    }
                });
                ok = true;
            } catch (Exception e) {
                Log.w("Perlin", "private storage migration failed", e);
                ok = false;
            }
            final boolean moved = ok;
            runOnUiThread(() -> {
                migrating = false;
                if (isFinishing() || isDestroyed()) return;
                if (moved) launch();
                else new AlertDialog.Builder(this).setTitle("Couldn't move Perlin's files")
                    .setMessage("The old data is intact. Free up space, then retry the migration.")
                    .setCancelable(false).setPositiveButton("Try again", (d, w) -> proceed())
                    .setNegativeButton("Exit", (d, w) -> finish()).show();
            });
        }, "perlin-storage-move").start();
    }

    private void launch() {
        if (started) return;
        started = true;
        Intent game = new Intent(this, PerlinActivity.class);
        if (getIntent() != null && getIntent().getData() != null) game.setData(getIntent().getData());
        game.addFlags(Intent.FLAG_ACTIVITY_NO_ANIMATION);
        startActivity(game);
        finish();
        overridePendingTransition(0, 0);
    }
}
