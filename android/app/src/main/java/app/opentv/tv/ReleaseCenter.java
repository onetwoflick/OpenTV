package app.opentv.tv;

import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.os.Build;
import android.widget.Toast;
import org.json.JSONObject;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.Locale;
import java.util.concurrent.Executors;

/** Local release inbox. Only Android's installer can replace the running app. */
final class ReleaseCenter {
    private static final String STABLE = "app.opentv.tv";
    private static final java.util.concurrent.Executor IO = Executors.newSingleThreadExecutor();
    private final MainActivity a;
    private final SharedPreferences prefs;

    private ReleaseCenter(MainActivity activity) {
        a = activity;
        prefs = a.getSharedPreferences("release-center", 0);
    }
    static void open(MainActivity a, boolean manual) {
        if (!BuildConfig.APPLICATION_ID.equals(STABLE + ".beta")) return;
        ReleaseCenter center = new ReleaseCenter(a);
        if (manual) center.menu();
        else center.check(center.channel(), false);
    }
    private boolean alive() { return !a.isFinishing() && !a.isDestroyed(); }
    private String channel() { return prefs.getString("channel", "beta"); }
    private AlertDialog.Builder panel(String title) {
        return new AlertDialog.Builder(a, android.R.style.Theme_Material_Dialog_Alert).setTitle(title);
    }
    private void message(String title, String text) {
        if (alive()) panel(title).setMessage(text).setPositiveButton("OK", null).show();
    }
    private void menu() {
        if (!alive()) return;
        String[] rows = {"Check for updates", "Update channel     •     " + channel(),
                "Version history & release notes", "Open Stable     •     Separate app",
                "Restore Beta to the 3.2.11 player"};
        panel("OpenTV Beta   " + BuildConfig.VERSION_NAME + "   (" + BuildConfig.VERSION_CODE + ")")
                .setItems(rows, (d, i) -> {
                    switch (i) {
                        case 0: check(channel(), true); break;
                        case 1: channels(); break;
                        case 2: history(); break;
                        case 3: launchStable(); break;
                        case 4: check("recovery", true); break;
                    }
                }).setNegativeButton("Close", null).show();
    }
    private void channels() {
        String[] rows = {"Beta builds", "Stable releases for Beta"};
        panel("Local updates for this app only").setSingleChoiceItems(rows,
                channel().equals("beta") ? 0 : 1, (d, i) -> {
                    prefs.edit().putString("channel", i == 0 ? "beta" : "stable").apply();
                    d.dismiss();
                    menu();
                }).setNegativeButton("Cancel", null).show();
    }
    private static String read(InputStream input) throws IOException {
        try (InputStream in = input; ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] b = new byte[4096];
            int n;
            while ((n = in.read(b)) != -1) {
                if (out.size() + n > 65536) throw new IOException("Release information is too large.");
                out.write(b, 0, n);
            }
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        }
    }
    private void history() {
        try { message("Release history", "Installed   " + BuildConfig.VERSION_NAME + "\n\n" +
                read(a.getAssets().open("history.txt"))); }
        catch (IOException ex) { message("History unavailable", ex.getMessage()); }
    }
    private void launchStable() {
        PackageManager pm = a.getPackageManager();
        Intent intent = pm.getLeanbackLaunchIntentForPackage(STABLE);
        if (intent == null) intent = pm.getLaunchIntentForPackage(STABLE);
        try {
            if (intent == null || pm.checkSignatures(STABLE, a.getPackageName()) != PackageManager.SIGNATURE_MATCH)
                throw new IllegalStateException();
            a.startActivity(intent);
        } catch (RuntimeException ex) { message("Stable unavailable", "A matching OpenTV installation was not found."); }
    }

    private void check(String track, boolean manual) {
        IO.execute(() -> {
            try {
                File folder = a.getExternalFilesDir("releases");
                if (folder == null) throw new IOException("Local storage is unavailable.");
                File index = new File(folder, "version-" + track + ".json");
                if (!index.isFile()) throw new IOException("No " + track + " build has been staged on this TV.");
                JSONObject item = new JSONObject(read(new FileInputStream(index)));
                String version = item.getString("versionName");
                int code = item.getInt("versionCode");
                String hash = item.getString("sha256");
                String filename = "OpenTV-" + track + ".apk";
                if (!track.equals(item.getString("channel")) || !filename.equals(item.getString("file"))
                        || !a.getPackageName().equals(item.getString("applicationId"))
                        || !hash.matches("[a-fA-F0-9]{64}") || !version.matches("[0-9A-Za-z.-]{1,48}")
                        || (track.equals("recovery") && !version.equals("3.2.11-recovery." + code))
                        || (track.equals("beta") && !version.contains("-beta."))
                        || (track.equals("stable") && !version.matches("[0-9]+[.][0-9]+[.][0-9]+")))
                    throw new IOException("Release information does not match this channel.");
                if (code <= BuildConfig.VERSION_CODE)
                    throw new IOException("No newer " + track + " build is staged. Installed build " + BuildConfig.VERSION_CODE + ".");
                File source = new File(folder, filename);
                if (!source.isFile()) throw new IOException("The staged APK is missing.");
                String notes = item.optString("releaseNotes", "");
                a.runOnUiThread(() -> {
                    if (!alive() || (!manual && (!track.equals(channel()) || !a.hasWindowFocus()))) return;
                    boolean recovery = track.equals("recovery");
                    AlertDialog prompt = panel(recovery ? "Restore Beta to 3.2.11?" : "Update OpenTV Beta?")
                            .setMessage(BuildConfig.VERSION_NAME + "   →   " + version + "  (" + code + ")\n\n" + notes
                                    + "\n\nOnly Beta will change. The separate Stable app stays installed.")
                            .setNegativeButton("Cancel", null)
                            .setPositiveButton(recovery ? "Verify and restore" : "Verify and install",
                                    (d, i) -> verify(source, hash, version, code)).show();
                    prompt.getButton(AlertDialog.BUTTON_NEGATIVE).requestFocus();
                });
            } catch (Exception ex) {
                if (manual) a.runOnUiThread(() -> message("Local updates", ex.getMessage()));
            }
        });
    }

    private void verify(File source, String hash, String version, int code) {
        Toast.makeText(a, "Checking APK and signature…", Toast.LENGTH_SHORT).show();
        IO.execute(() -> {
            File apk = new File(a.getCacheDir(), "update.apk");
            try {
                MessageDigest digest = MessageDigest.getInstance("SHA-256");
                try (InputStream in = new FileInputStream(source); OutputStream out = new FileOutputStream(apk)) {
                    byte[] block = new byte[65536];
                    int n, total = 0;
                    while ((n = in.read(block)) != -1) {
                        if ((total += n) > 64 * 1024 * 1024) throw new IOException("APK is too large.");
                        digest.update(block, 0, n);
                        out.write(block, 0, n);
                    }
                }
                StringBuilder hex = new StringBuilder();
                for (byte b : digest.digest()) hex.append(String.format(Locale.ROOT, "%02x", b));
                if (!hex.toString().equalsIgnoreCase(hash)) throw new IOException("APK checksum mismatch.");
                PackageManager pm = a.getPackageManager();
                PackageInfo self = pm.getPackageInfo(a.getPackageName(), PackageManager.GET_SIGNATURES);
                PackageInfo next = pm.getPackageArchiveInfo(apk.getPath(), PackageManager.GET_SIGNATURES);
                if (next == null || !self.packageName.equals(next.packageName) || next.versionCode != code
                        || code <= self.versionCode || !version.equals(next.versionName)
                        || self.signatures == null || self.signatures.length == 0
                        || !Arrays.equals(self.signatures, next.signatures))
                    throw new IOException("APK package, version or signer mismatch.");
                a.runOnUiThread(() -> {
                    if (!alive()) return;
                    if (Build.VERSION.SDK_INT >= 26 && !pm.canRequestPackageInstalls()) {
                        panel("Installation permission needed")
                                .setMessage("Allow OpenTV Beta to install apps, then return and select this release again.")
                                .setNegativeButton("Cancel", null)
                                .setPositiveButton("Settings", (d, i) -> MainActivity.openInstallList(a)).show();
                        return;
                    }
                    try { MainActivity.install(a, apk); }
                    catch (Exception e) { message("Installer unavailable", e.getMessage()); }
                });
            } catch (Exception ex) {
                apk.delete();
                a.runOnUiThread(() -> message("Installation stopped", ex.getMessage()));
            }
        });
    }
}
