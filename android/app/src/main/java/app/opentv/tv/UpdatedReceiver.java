package app.opentv.tv;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.Build;

import java.io.File;

/* Reopens OpenTV automatically after an in-app update completes when permitted. */
public class UpdatedReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context c, Intent i) {
        if (!Intent.ACTION_MY_PACKAGE_REPLACED.equals(i.getAction())) return;
        File m = new File(c.getFilesDir(), "update.reopen");
        if (!m.exists() || System.currentTimeMillis() - m.lastModified() > 10 * 60 * 1000) return;
        m.delete();
        boolean may = Build.VERSION.SDK_INT < 29 || android.provider.Settings.canDrawOverlays(c);
        MainActivity.log("[update] replaced; " + (may ? "opening OpenTV again" : "installer opens it"));
        if (!may) return;
        try { c.startActivity(new Intent(c, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)); } catch (Throwable e) { }
    }
}
