package io.perlin.client;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Arrays;

public final class AndroidStorageMigrationSelfTest {
    private static int checks;
    private static void check(boolean value, String name) {
        checks++;
        if (!value) throw new AssertionError(name);
    }
    private static void put(File f, byte[] bytes) throws IOException {
        StorageMigration.mkdir(f.getParentFile()); Files.write(f.toPath(), bytes);
    }
    private static byte[] get(File f) throws IOException { return Files.readAllBytes(f.toPath()); }
    public static void main(String[] args) throws Exception {
        File root = Files.createTempDirectory("perlin-migration-test").toFile();
        try {
            StorageMigration migration = new StorageMigration();
            File source = new File(root, "shared"), target = new File(root, "private");
            File recovery = new File(target, "migration-recovery/shared");
            byte[] old = {1, 2, 3}, current = {4, 5, 6};
            put(new File(source, "worlds/a/level.dat"), old);
            put(new File(source, "options.json"), old);
            put(new File(source, "skins/avatar.png"), current);
            put(new File(source, ".nomedia"), new byte[0]);
            put(new File(target, "options.json"), current);
            put(new File(target, ".nomedia"), new byte[0]);
            migration.copy(source, target, recovery, (d, t) -> check(d <= t, "progress"));
            check(Arrays.equals(get(new File(target, "worlds/a/level.dat")), old), "world copied");
            check(Arrays.equals(get(new File(target, "options.json")), current), "private settings preserved");
            check(Arrays.equals(get(new File(recovery, "options.json")), old), "conflicting old settings preserved");
            check(source.exists(), "copy does not delete source");
            migration.copy(source, target, recovery, (d, t) -> {});
            check(!new File(recovery, "options.json.1").exists(), "retry is idempotent");
            check(migration.removeVerified(source) && !source.exists(), "delete after verified commit");
            check(new File(target, ".nomedia").exists(), "private marker survives");
            put(new File(source, "modified"), old);
            put(new File(source, ".nomedia"), new byte[0]);
            migration.copy(source, target, recovery, (d, t) -> {});
            put(new File(source, "modified"), current);
            put(new File(source, "late"), old);
            check(!migration.removeVerified(source), "cleanup reports unverified leftovers");
            check(Arrays.equals(get(new File(source, "modified")), current), "changed file survives cleanup");
            check(Arrays.equals(get(new File(source, "late")), old), "new file survives cleanup");
            check(new File(source, ".nomedia").exists(), "leftovers retain media exclusion");
            File other = new File(root, "interrupted");
            put(new File(other, "file"), old);
            File blocked = new File(root, "blocked"); put(blocked, current);
            boolean refused = false;
            try { migration.copy(other, new File(blocked, "child"), new File(blocked, "recovery"), (d,t) -> {}); }
            catch (IOException expected) { refused = true; }
            check(refused && Arrays.equals(get(new File(other, "file")), old), "failed migration preserves source");
            refused = false;
            try { migration.copy(other, new File(other, "inside"), recovery, (d,t) -> {}); }
            catch (IOException expected) { refused = true; }
            check(refused && other.exists(), "reject overlapping migration roots");
            System.out.println("android_storage_migration_selftest: " + checks + " checks passed");
        } finally {
            try (var files = Files.walk(root.toPath())) {
                for (var path : files.sorted(java.util.Comparator.reverseOrder()).toArray(java.nio.file.Path[]::new))
                    Files.delete(path);
            }
        }
    }
}
