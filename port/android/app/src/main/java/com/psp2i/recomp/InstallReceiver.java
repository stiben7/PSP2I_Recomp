package com.psp2i.recomp;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.util.Log;

/* Android's answers to an update: its own "install this update?" screen first, then whether it worked. Not exported. */
public final class InstallReceiver extends BroadcastReceiver {
    @Override public void onReceive(Context c, Intent i) {
        final int st = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        final String msg = i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);
        if (st == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            final Intent confirm = i.getParcelableExtra(Intent.EXTRA_INTENT);
            if (confirm == null) return;
            try { c.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)); }
            catch (RuntimeException e) { LauncherActivity.installAnswer("Android's install screen did not open."); }
            return;
        }
        Log.i("psp2i", "update: installer status " + st + (msg != null ? ", " + msg : ""));
        if (st == PackageInstaller.STATUS_SUCCESS) return;
        LauncherActivity.installAnswer(st == PackageInstaller.STATUS_FAILURE_ABORTED ? "The update was not installed. You can try again any time."
            : st == PackageInstaller.STATUS_FAILURE_STORAGE ? "There is not enough free space to install the update."
            : st == PackageInstaller.STATUS_FAILURE_CONFLICT || st == PackageInstaller.STATUS_FAILURE_INCOMPATIBLE
              ? "This copy of the app was signed with another key (for example one you built yourself), so Android cannot update it. Uninstall it first, then install the new version. Your data folder stays."
            : "Android did not install the update" + (msg != null ? ": " + msg : "."));
    }
}
