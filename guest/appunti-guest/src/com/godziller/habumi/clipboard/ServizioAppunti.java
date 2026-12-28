package com.godziller.habumi.clipboard;

import android.app.Service;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Log;

import java.io.DataInputStream;
import java.io.BufferedInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;

/**
 * Keeps the guest clipboard in sync with the host clipboard.
 *
 * CHANNEL. A TCP connection to 10.0.2.2, i.e. the host seen through QEMU's
 * existing SLIRP. The guest connects out, not the other way around: that way
 * the shell does not need to know when the VM exists, and a guest reboot
 * recovers on its own.
 *
 * FRAMING, identical to the host side (app/shell/clipboard-frame.c): 4-byte
 * big-endian length prefix, followed by UTF-8 text with no terminator. Not
 * newline-terminated lines, because clipboards are naturally multiline and a
 * length prefix requires no escaping.
 *
 * LIMIT. 1 MiB, and anything larger is REJECTED instead of truncated: a
 * silently truncated clipboard is worse than one that was not transferred.
 *
 * ECHO GUARD, without which everything loops forever.
 * The host writes to the guest, the guest listener fires, the guest sends it
 * back to the host, the host writes it again: a feedback loop is how this
 * feature breaks. We remember the LAST VALUE received from the host -- the
 * value itself, not a flag or a counter -- and refuse to echo it back. A flag
 * is not enough because we do not know how many times or when the listener
 * will fire; the value answers the right question: "did this text come from
 * me or from them?".
 */
public final class ServizioAppunti extends Service {

    private static final String TAG = "HabumiAppunti";

    /** The host as seen from the guest through SLIRP. */
    private static final String HOST = "10.0.2.2";

    /**
     * Must match the porta_appunti key in runtime/bin/config.txt (same
     * default). This app lives inside system.img: changing the port on the
     * shell without rebuilding the APK means the guest stops connecting and
     * tells no one, because an absent shell is a normal case.
     */
    private static final int PORTA = 15556;

    /** 1 MiB. Larger payloads are rejected, not truncated. */
    private static final int TETTO_BYTE = 1024 * 1024;

    private static final int ATTESA_MIN_MS = 1000;
    private static final int ATTESA_MAX_MS = 30000;
    private static final int TIMEOUT_CONNESSIONE_MS = 2000;

    private ClipboardManager appunti;
    private Handler mano;

    private volatile boolean vivo;
    private volatile OutputStream uscita;
    private volatile Socket presa;

    private Thread filoRete;
    private Thread filoInvio;

    /**
     * ECHO GUARD. The last text received from the host: when the clipboard
     * listener fires because we wrote it, this comparison prevents sending it
     * back in an infinite loop.
     */
    private volatile String ultimoRicevuto;

    /**
     * Pending text waiting to be sent, a single slot. A new value overwrites
     * the old one instead of queueing: only the latest clipboard state matters,
     * and a queue built up while the shell is absent would dump a burst of
     * stale values onto the host upon reconnection.
     * Guarded by serratura.
     */
    private String inAttesa;
    private final Object serratura = new Object();

    private final ClipboardManager.OnPrimaryClipChangedListener ascoltatore =
            new ClipboardManager.OnPrimaryClipChangedListener() {
                @Override
                public void onPrimaryClipChanged() {
                    appuntiGuestCambiati();
                }
            };

    @Override
    public void onCreate() {
        super.onCreate();
        vivo = true;
        mano = new Handler(Looper.getMainLooper());
        appunti = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (appunti == null) {
            Log.e(TAG, "nessun ClipboardManager: mi fermo");
            stopSelf();
            return;
        }
        appunti.addPrimaryClipChangedListener(ascoltatore);

        filoRete = new Thread(new Runnable() {
            @Override
            public void run() {
                cicloRete();
            }
        }, "appunti-rete");
        filoRete.setDaemon(true);
        filoRete.start();

        // Separate thread for sending: the clipboard listener runs on the main
        // thread, where writing to a socket triggers NetworkOnMainThreadException.
        filoInvio = new Thread(new Runnable() {
            @Override
            public void run() {
                cicloInvio();
            }
        }, "appunti-invio");
        filoInvio.setDaemon(true);
        filoInvio.start();
    }

    @Override
    public int onStartCommand(Intent intento, int bandiere, int idAvvio) {
        // START_STICKY: if the system kills the process under memory pressure,
        // it restarts it on its own; nobody is there to relaunch it manually
        // because the app has no UI.
        return START_STICKY;
    }

    @Override
    public IBinder onBind(Intent intento) {
        return null;
    }

    @Override
    public void onDestroy() {
        vivo = false;
        if (appunti != null) {
            appunti.removePrimaryClipChangedListener(ascoltatore);
        }
        chiudiSilenzioso(presa);
        synchronized (serratura) {
            serratura.notifyAll();
        }
        if (filoRete != null) {
            filoRete.interrupt();
        }
        if (filoInvio != null) {
            filoInvio.interrupt();
        }
        super.onDestroy();
    }

    /* ------------------------------------------------------------- network */

    /**
     * Connect, read until disconnect, reconnect with backoff.
     *
     * SILENTLY. The shell may well not be running: the emulator can also be
     * started via start-android.ps1 without the shell, which is normal, not an
     * error. Logging every failed attempt would spam logcat for the entire
     * session. We only log rare events: successful connection and disconnect.
     */
    private void cicloRete() {
        int attesa = ATTESA_MIN_MS;
        while (vivo) {
            Socket s = null;
            boolean eraConnesso = false;
            try {
                s = new Socket();
                s.connect(new InetSocketAddress(HOST, PORTA), TIMEOUT_CONNESSIONE_MS);
                // Clipboard payloads are short, isolated messages: Nagle's
                // delay would only add latency to a paste.
                s.setTcpNoDelay(true);
                presa = s;
                uscita = s.getOutputStream();
                eraConnesso = true;
                attesa = ATTESA_MIN_MS;
                Log.i(TAG, "connesso al guscio su " + HOST + ":" + PORTA);
                leggi(s);
            } catch (IOException e) {
                // Deliberately silent: see the method comment.
            } finally {
                uscita = null;
                presa = null;
                chiudiSilenzioso(s);
            }
            if (eraConnesso) {
                Log.i(TAG, "connessione col guscio caduta, riprovo");
            }
            if (!vivo) {
                break;
            }
            try {
                Thread.sleep(attesa);
            } catch (InterruptedException ie) {
                Thread.currentThread().interrupt();
                break;
            }
            attesa = Math.min(attesa * 2, ATTESA_MAX_MS);
        }
    }

    /** Reads frames as long as the connection holds. Returns on drop or reject. */
    private void leggi(Socket s) throws IOException {
        DataInputStream ingresso =
                new DataInputStream(new BufferedInputStream(s.getInputStream()));
        while (vivo) {
            // readInt is big-endian by definition: it matches the host-side
            // frame format, not a coincidence to verify manually.
            int lung = ingresso.readInt();
            if (lung < 0 || lung > TETTO_BYTE) {
                // Malformed frame or over the limit: close and wait for the
                // next connection instead of trying to parse it. Printed
                // unsigned because a length is non-negative.
                Log.w(TAG, "trama di " + (lung & 0xFFFFFFFFL)
                        + " byte, oltre il tetto di " + TETTO_BYTE + ": chiudo");
                return;
            }
            byte[] grezzo = new byte[lung];
            ingresso.readFully(grezzo);
            consegnaAgliAppunti(new String(grezzo, StandardCharsets.UTF_8));
        }
    }

    private void cicloInvio() {
        while (vivo) {
            String testo;
            synchronized (serratura) {
                while (vivo && inAttesa == null) {
                    try {
                        serratura.wait();
                    } catch (InterruptedException ie) {
                        Thread.currentThread().interrupt();
                        return;
                    }
                }
                testo = inAttesa;
                inAttesa = null;
            }
            if (testo == null) {
                continue;
            }
            OutputStream o = uscita;
            if (o == null) {
                // Shell absent: drop the value, intentionally. Sending it on
                // reconnect would overwrite the host clipboard with something
                // the user copied minutes ago.
                continue;
            }
            try {
                spedisci(o, testo);
            } catch (IOException e) {
                // The network thread handles disconnects: closing the socket
                // here is enough to unblock readInt.
                chiudiSilenzioso(presa);
            }
        }
    }

    private void spedisci(OutputStream o, String testo) throws IOException {
        byte[] corpo = testo.getBytes(StandardCharsets.UTF_8);
        if (corpo.length > TETTO_BYTE) {
            Log.w(TAG, "appunti di " + corpo.length + " byte, oltre il tetto di "
                    + TETTO_BYTE + ": rifiutati invece che troncati");
            return;
        }
        byte[] trama = new byte[4 + corpo.length];
        trama[0] = (byte) (corpo.length >>> 24);
        trama[1] = (byte) (corpo.length >>> 16);
        trama[2] = (byte) (corpo.length >>> 8);
        trama[3] = (byte) corpo.length;
        System.arraycopy(corpo, 0, trama, 4, corpo.length);
        // Single write: length and payload are never split, even if the
        // connection drops midway.
        o.write(trama);
        o.flush();
    }

    private static void chiudiSilenzioso(Socket s) {
        if (s == null) {
            return;
        }
        try {
            s.close();
        } catch (IOException e) {
            // Closing an already-dead socket is not noteworthy.
        }
    }

    /* ----------------------------------------------------------- clipboard */

    /** Text arrived from the host: put it into the guest clipboard. */
    private void consegnaAgliAppunti(final String testo) {
        // GUARD: record BEFORE writing. setPrimaryClip triggers the listener,
        // and if the value were not already stored, the listener would send it
        // back to the host, which would write it here again, forever.
        ultimoRicevuto = testo;
        mano.post(new Runnable() {
            @Override
            public void run() {
                try {
                    appunti.setPrimaryClip(ClipData.newPlainText("", testo));
                } catch (RuntimeException e) {
                    Log.w(TAG, "setPrimaryClip rifiutato: " + e);
                }
            }
        });
    }

    /** Guest clipboard changed: maybe send it to the host. */
    private void appuntiGuestCambiati() {
        ClipData dati;
        try {
            dati = appunti.getPrimaryClip();
        } catch (SecurityException e) {
            // Without READ_CLIPBOARD_IN_BACKGROUND we land here, which is the
            // one failure worth logging: the APK is not platform-signed.
            Log.w(TAG, "lettura degli appunti negata: " + e);
            return;
        }
        if (dati == null || dati.getItemCount() == 0) {
            return;
        }
        // getText instead of coerceToText: an image or URI returns null and is
        // silently ignored, which is what should happen for non-text copies.
        CharSequence cs = dati.getItemAt(0).getText();
        if (cs == null) {
            return;
        }
        String testo = cs.toString();
        if (testo.equals(ultimoRicevuto)) {
            // ECHO GUARD: the host wrote this text, not the guest user.
            // Sending it back would close the loop.
            return;
        }
        synchronized (serratura) {
            inAttesa = testo;
            serratura.notifyAll();
        }
    }
}
