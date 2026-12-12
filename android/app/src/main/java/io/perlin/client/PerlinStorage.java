package io.perlin.client;

import android.Manifest;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Environment;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

final class PerlinStorage {
    static final String PREFS = "perlin_storage";
    static final String KEY_DIR = "data_dir";
    static final String KEY_SKIP_SHARED = "skip_shared_migration";
    static final String KEY_SHARED_MIGRATED = "shared_migrated_to_internal";
    static final String KEY_EXTERNAL_MIGRATED = "external_migrated_to_internal";

    private PerlinStorage() {}

    static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static File sharedDir() {
        return new File(new File(Environment.getExternalStorageDirectory(), "games"), "Perlin");
    }

    static File chosenDir(Context context) {
        return new File(context.getFilesDir(), "Perlin");
    }

    static File externalDir(Context context) {
        File external = context.getExternalFilesDir(null);
        return external == null ? null : new File(external, "Perlin");
    }

    static boolean sharedAccess(Context context) {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return context.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
    }

    static boolean needsSharedPermission(Context context) {
        SharedPreferences p = prefs(context);
        return !sharedAccess(context) && !p.getBoolean(KEY_SKIP_SHARED, false) &&
                !p.getBoolean(KEY_SHARED_MIGRATED, false) &&
                sharedDir().getAbsolutePath().equals(p.getString(KEY_DIR, ""));
    }

    static boolean hasContent(File dir) {
        String[] names = dir == null ? null : dir.list();
        return names != null && names.length > 0;
    }

    static boolean needsMove(Context context) {
        SharedPreferences p = prefs(context);
        return (sharedAccess(context) && !p.getBoolean(KEY_SHARED_MIGRATED, false) && hasContent(sharedDir())) ||
                (!p.getBoolean(KEY_EXTERNAL_MIGRATED, false) && hasContent(externalDir(context)));
    }

    static synchronized void migrate(Context context, StorageMigration.Progress progress) throws IOException {
        File target = chosenDir(context);
        StorageMigration.mkdir(target);
        new File(target, ".nomedia").createNewFile();
        SharedPreferences p = prefs(context);
        List<File> sources = new ArrayList<>();
        if (sharedAccess(context) && !p.getBoolean(KEY_SHARED_MIGRATED, false) && hasContent(sharedDir()))
            sources.add(sharedDir());
        File external = externalDir(context);
        if (!p.getBoolean(KEY_EXTERNAL_MIGRATED, false) && hasContent(external)) sources.add(external);
        StorageMigration migration = new StorageMigration();
        // The most recent shared installation takes priority on a normal upgrade.
        // Conflicts from older installations are kept separately, not overwritten.
        for (File source : sources) {
            new File(source, ".nomedia").createNewFile();
            String name = source.equals(sharedDir()) ? "shared" : "external";
            migration.copy(source, target, new File(new File(target, "migration-recovery"), name), progress);
        }
        // Commit the migration before deleting old copies. If the process dies
        // during the copy, no source is deleted and the next launch retries.
        SharedPreferences.Editor edit = p.edit().putString(KEY_DIR, target.getAbsolutePath());
        for (File source : sources)
            edit.putBoolean(source.equals(sharedDir()) ? KEY_SHARED_MIGRATED : KEY_EXTERNAL_MIGRATED, true);
        if (!edit.commit()) throw new IOException("could not record completed migration");
        for (File source : sources) {
            if (!migration.removeVerified(source))
                Log.w("Perlin", "Old data retained at " + source + " (migration succeeded; .nomedia retained)");
        }
    }
}
