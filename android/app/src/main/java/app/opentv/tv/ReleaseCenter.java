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

/** GitHub Beta feed and local recovery inbox. Only Android's installer can replace the running app. */
final class ReleaseCenter {
    private static final String FEED = "https://raw.githubusercontent.com/onetwoflick/OpenTV/v3-development/";
    private static final String TAG = "OpenTVUpdates";
    private static final java.util.concurrent.atomic.AtomicBoolean busy = new java.util.concurrent.atomic.AtomicBoolean();
    private static final String STABLE = "app.opentv.tv";
    private static final java.util.concurrent.Executor IO = Executors.newSingleThreadExecutor();
    private final MainActivity a;
    private final SharedPreferences prefs;

    private ReleaseCenter(MainActivity activity) {
        a = activity;
        prefs = a.getSharedPreferences("release-center", 0);
    }
    static void open(MainActivity a, int mode) {
        if (!BuildConfig.APPLICATION_ID.equals(STABLE + ".beta")) return;
        ReleaseCenter center = new ReleaseCenter(a);
        if (mode == 2) center.menu();
        else if (mode == 1) center.check(center.channel(), true);
        else a.getWindow().getDecorView().postDelayed(() -> {
            if (center.alive()) center.check(center.channel(), false);
        }, 1800);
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
        String[] rows = {"Release notes", "Update channel", "Recovery"};
        panel("Advanced   ·   " + BuildConfig.VERSION_NAME)
                .setItems(rows, (d, i) -> {
                    if (i == 0) history();
                    else if (i == 1) channels();
                    else panel("Recovery").setItems(new String[]{"Open Stable", "Restore Beta to 3.2.11"},
                            (dialog, choice) -> {
                                if (choice == 0) launchStable();
                                else check("recovery", true);
                            }).show();
                }).show();
    }
    private void channels() {
        String[] rows = {"Beta updates from GitHub", "Approved local builds"};
        panel("OpenTV Beta updates").setSingleChoiceItems(rows,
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

    // Only these two paths are requested. Never follow a manifest-supplied URL.
    private static InputStream github(String name, String revision) throws IOException {
        java.net.URL url = new java.net.URL(FEED + name + "?v=" + revision);
        javax.net.ssl.HttpsURLConnection c = (javax.net.ssl.HttpsURLConnection)url.openConnection();
        c.setInstanceFollowRedirects(false);
        c.setConnectTimeout(10000);
        c.setReadTimeout(20000);
        c.setUseCaches(false);
        c.setRequestProperty("Cache-Control", "no-cache");
        c.setRequestProperty("User-Agent", "OpenTV-Beta/" + BuildConfig.VERSION_NAME);
        try {
            int status = c.getResponseCode();
            if (status != 200) throw new IOException("GitHub returned HTTP " + status);
            return new FilterInputStream(c.getInputStream()) {
                @Override public void close() throws IOException {
                    try { super.close(); } finally { c.disconnect(); }
                }
            };
        } catch (IOException ex) {
            c.disconnect();
            throw ex;
        }
    }

    private void check(String track, boolean manual) {
        if (!busy.compareAndSet(false, true)) return;
        if (manual && track.equals("beta"))
            Toast.makeText(a, "Checking for updates…", Toast.LENGTH_SHORT).show();
        IO.execute(() -> {
            try {
                boolean remote = track.equals("beta");
                JSONObject item;
                File folder = a.getExternalFilesDir("releases");
                if (remote) {
                    item = new JSONObject(read(github("version-beta.json", Long.toString(System.currentTimeMillis()))));
                    if (!(FEED + "OpenTV-beta.apk").equals(item.getString("apkUrl")))
                        throw new IOException("Unexpected APK location.");
                } else {
                    if (folder == null) throw new IOException("Local storage is unavailable.");
                    File index = new File(folder, "version-" + track + ".json");
                    if (!index.isFile()) throw new IOException(track.equals("recovery") ?
                            "Recovery is not available on this TV." : "No local update available.");
                    item = new JSONObject(read(new FileInputStream(index)));
                }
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
                android.util.Log.i(TAG, track + " checked " + code + " installed " + BuildConfig.VERSION_CODE
                        + (manual ? " manual" : " startup"));
                if (remote && code <= BuildConfig.VERSION_CODE) {
                    if (manual) a.runOnUiThread(() -> {
                        if (alive()) Toast.makeText(a, "OpenTV Beta is up to date", Toast.LENGTH_SHORT).show();
                    });
                    return;
                }
                if (code <= BuildConfig.VERSION_CODE)
                    throw new IOException("No newer version available.");
                File source = remote ? null : new File(folder, filename);
                if (!remote && !source.isFile()) throw new IOException("The staged APK is missing.");
                String notes = item.optString("releaseNotes", "");
                a.runOnUiThread(() -> {
                    if (!alive() || !a.hasWindowFocus() || (!track.equals("recovery") && !track.equals(channel()))) return;
                    boolean recovery = track.equals("recovery");
                    AlertDialog prompt = panel(recovery ? "Restore Beta to 3.2.11?" : "Update OpenTV Beta?")
                            .setMessage(BuildConfig.VERSION_NAME + "   →   " + version + "  (" + code + ")\n\n" + notes
                                    + "\n\nOnly Beta will change. The separate Stable app stays installed.")
                            .setNegativeButton(recovery ? "Cancel" : "Later", null)
                            .setPositiveButton(recovery ? "Verify and restore" : "Download and install",
                                    (d, i) -> verify(source, hash, version, code)).show();
                    prompt.getButton(AlertDialog.BUTTON_NEGATIVE).requestFocus();
                });
            } catch (Exception ex) {
                android.util.Log.w(TAG, "Check failed: " + ex.getClass().getSimpleName());
                if (manual) a.runOnUiThread(() -> {
                    if (alive()) Toast.makeText(a, track.equals("beta") ?
                            "Could not check GitHub. Please try again." : ex.getMessage(), Toast.LENGTH_LONG).show();
                });
            } finally {
                busy.set(false);
            }
        });
    }

    private void verify(File source, String hash, String version, int code) {
        if (Build.VERSION.SDK_INT >= 26 && !a.getPackageManager().canRequestPackageInstalls()) {
            panel("Allow installation")
                    .setMessage("Allow OpenTV Beta to install apps, then return to Software Update and try again.")
                    .setNegativeButton("Cancel", null)
                    .setPositiveButton("Settings", (d, i) -> MainActivity.openInstallList(a)).show();
            return;
        }
        if (!busy.compareAndSet(false, true)) return;
        java.util.concurrent.atomic.AtomicBoolean cancelled = new java.util.concurrent.atomic.AtomicBoolean();
        AlertDialog progress = panel(source == null ? "Downloading OpenTV Beta…" : "Checking recovery…")
                .setMessage("Preparing the update…")
                .setNegativeButton("Cancel", (d, i) -> cancelled.set(true))
                .setOnCancelListener(d -> cancelled.set(true)).show();
        IO.execute(() -> {
            File apk = new File(a.getCacheDir(), "update.apk");
            try {
                MessageDigest digest = MessageDigest.getInstance("SHA-256");
                try (InputStream in = source == null ? github("OpenTV-beta.apk", hash) : new FileInputStream(source); OutputStream out = new FileOutputStream(apk)) {
                    byte[] block = new byte[65536];
                    int n, total = 0, last = -1;
                    while ((n = in.read(block)) != -1) {
                        if ((total += n) > 64 * 1024 * 1024) throw new IOException("APK is too large.");
                        if (cancelled.get()) throw new IOException("Cancelled");
                        if (total / 524288 != last) {
                            last = total / 524288;
                            final int bytes = total;
                            a.runOnUiThread(() -> {
                                if (alive() && progress.isShowing())
                                    progress.setMessage(String.format(Locale.ROOT, "%.1f MB received", bytes / 1000000.0));
                            });
                        }
                        digest.update(block, 0, n);
                        out.write(block, 0, n);
                    }
                }
                a.runOnUiThread(() -> {
                    if (alive() && progress.isShowing()) progress.setMessage("Checking the update and signature…");
                });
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
                    busy.set(false);
                    if (!alive()) return;
                    progress.dismiss();
                    if (cancelled.get() || !MainActivity.inFront) { apk.delete(); return; }
                    try { MainActivity.install(a, apk); }
                    catch (Exception e) { message("Installer unavailable", e.getMessage()); }
                });
            } catch (Exception ex) {
                apk.delete();
                a.runOnUiThread(() -> {
                    busy.set(false);
                    if (!alive()) return;
                    progress.dismiss();
                    if (!cancelled.get()) message("Installation stopped", ex.getMessage());
                });
            }
        });
    }
}
