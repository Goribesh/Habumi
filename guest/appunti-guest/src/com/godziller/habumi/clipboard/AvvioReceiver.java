package com.godziller.habumi.clipboard;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/**
 * Starts ServizioAppunti once boot finishes.
 *
 * WHY A RECEIVER AND NOT AN ACTIVITY: the app has no UI and no one will ever
 * launch it manually. BOOT_COMPLETED is the only hook left, and it places the
 * app on the temporary background execution allowlist, so startService from
 * here is allowed even on API 33.
 */
public final class AvvioReceiver extends BroadcastReceiver {

    @Override
    public void onReceive(Context contesto, Intent intento) {
        if (intento == null || !Intent.ACTION_BOOT_COMPLETED.equals(intento.getAction())) {
            return;
        }
        contesto.startService(new Intent(contesto, ServizioAppunti.class));
    }
}
