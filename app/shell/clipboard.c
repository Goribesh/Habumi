/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* clipboard.c -- host side of shared clipboard: server, Windows clipboard
 * listener, and the wiring between them.
 *
 * WHAT DOES NOT LIVE HERE, which is why this file stays readable: frame format,
 * cap, and echo guard live in clipboard-frame.c, where they are tested without
 * networking or a VM. Only what a unit test cannot touch lives here -- Winsock,
 * WM_CLIPBOARDUPDATE, two threads -- and whenever a decision lands in this
 * file, it stops being unit-tested.
 *
 * THE TWO THREADS, and who touches what. The SERVER thread (created here) owns
 * the sockets, the read buffer, and frame assembly; the WINDOW thread (main.c)
 * owns the Windows clipboard. Neither does the other's job, and the two points
 * where they pass data are the only ones guarded by the lock:
 *
 *   guest  -> Windows: ap_verso_windows, delivered with PostMessage because
 *                      SetClipboardData REQUIRES the thread that owns the
 *                      window -- from another thread it does not fail with an
 *                      error, it does something different;
 *   Windows -> guest:  ap_verso_guest, picked up by the server thread on the
 *                      next turn. The window thread NEVER calls send(): a
 *                      guest that stops reading would stall send() until its
 *                      timeout, freezing the log panel with it. Same reason
 *                      the server does not run on the window thread.
 *
 * MEMORY. The cap is 1 MiB and six buffers must hold it (read, extract,
 * compose, the two handoff buffers, and the two echo guards remembering one
 * full value per direction): ~7 MiB of BSS, i.e., zero pages the OS backs only
 * when actually copied, inside a process that soon starts a 6 GB VM. Dynamic
 * allocation would add a failure mode to save untouched pages.
 */
#include <winsock2.h>   /* BEFORE windows.h: included after, windows.h pulls in
                         * first-generation winsock.h and the two headers
                         * redefine the same structs. The resulting error names
                         * fd_set, not include order. shell.h includes
                         * windows.h too, so this line must precede it too. */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "shell.h"
#include "clipboard-frame.h"

/* How often the server thread wakes when nothing happens.
 *
 * WHY A WAKEUP POLL INSTEAD OF ON-DEMAND WAKEUP: the thread does three things
 * (accept, read, send what the window left) and only the first two have a
 * descriptor select can wait on. Waking select for the third would mean a
 * loopback socket pair just to ring a doorbell. The cost of this choice is one
 * wakeup every 200 ms on a sleeping thread, and up to 200 ms delay between
 * Ctrl+C on Windows and arrival in the guest: invisible to whoever pastes. */
#define AP_PASSO_MS 200

/* How long a send is allowed before declaring it lost.
 *
 * NEEDED SO THE SERVER DOES NOT STALL: a guest that stops reading fills the
 * receive window, send blocks forever, and from then on the thread never
 * accepts a new connection -- the very path by which a restarted guest heals
 * itself. After send timeout, the connection CLOSES and is not retried: after
 * a timed-out send we do not know how many bytes left, so frame alignment is
 * lost and the only honest thing is to start over. */
#define AP_INVIO_MS 2000

/* The port compiled into the guest APK (PORTA in
 * guest/appunti-guest/src/com/godziller/habumi/clipboard/ServizioAppunti.java).
 * Used only to warn when porta_appunti differs from it: see appunti_avvia.
 * If the constant changes over there, it must change here too -- while they
 * are two numbers in two languages, the only defense is the shell noticing and
 * logging it. */
#define AP_PORTA_APK 15556

/* --- state --------------------------------------------------------------- */

static SOCKET ap_ascolto = INVALID_SOCKET;
/* ONE connection at a time. Only the server thread writes it; the window
 * thread reads it (to see if anyone is connected) under the lock, because a
 * moment sits between its check and the other thread closing it. */
static SOCKET ap_cliente = INVALID_SOCKET;
static HANDLE ap_thread_h;
static volatile LONG ap_fermare;
static CRITICAL_SECTION ap_lucchetto;
static bool ap_acceso;

/* Read buffer and already-arrived bytes not yet forming a complete frame.
 * Sized to the largest frame the cap allows: a max-size frame always fits
 * whole, so "doesn't fit" is not a state this code has to handle. Touched only
 * by the server thread. */
static unsigned char ap_rx[AP_TRAMA_INTESTAZIONE + AP_TETTO_BYTE];
static size_t ap_rx_n;
/* Where ap_trama_estrai delivers text, and where outgoing frames are composed.
 * Both owned solely by the server thread. */
static char ap_rx_testo[AP_TETTO_BYTE];
static unsigned char ap_tx[AP_TRAMA_INTESTAZIONE + AP_TETTO_BYTE];

/* Server -> window handoff. */
static char ap_verso_windows[AP_TETTO_BYTE];
static size_t ap_verso_windows_n;
static bool ap_verso_windows_pronto;

/* Window -> server handoff. One extra byte over the cap because UTF-16
 * conversion lands here and brings its terminator: the FRAME does not carry
 * it, but WideCharToMultiByte writes it anyway and without this byte a text
 * right at the cap would overflow by one. */
static char ap_verso_guest[AP_TETTO_BYTE + 1];
static size_t ap_verso_guest_n;
static bool ap_verso_guest_pronto;

/* THE TWO ECHO GUARDS, one per direction, both required.
 *
 * ap_eco_dal_guest remembers the last text RECEIVED from the guest and is
 * checked before sending: without it, writing to the Windows clipboard fires
 * WM_CLIPBOARDUPDATE, that text goes back to the guest, the guest writes it to
 * its clipboard, its listener fires, and both sides bounce the same line
 * forever. That is how this feature breaks.
 *
 * ap_eco_verso_guest remembers the last text SENT and is checked before
 * writing to the Windows clipboard: closes the same loop in the other
 * direction, and does not rely on the guest app having its own guard. A single
 * guard would work only while the other side is bug-free, making the loop
 * rarer instead of impossible.
 *
 * Static, not local: ApEco weighs a full AP_TETTO_BYTE and Windows' default
 * stack is 1 MiB -- one of these on the stack blows before the first line.
 *
 * ap_eco_verso_guest is touched only by the server thread (written on send,
 * read on receive). ap_eco_dal_guest is written by the server and read by the
 * window, so it goes through the lock. */
static ApEco ap_eco_dal_guest;
static ApEco ap_eco_verso_guest;

/* "Guest absence already logged." See appunti_host_cambiati for why that line
 * is not repeated. Under lock: written by window, cleared by server on
 * connect. */
static bool ap_assenza_detta;

/* --- server thread ------------------------------------------------------- */

/* Declared length from the four header bytes, ONLY for the log message: the
 * decision to refuse was already made by ap_trama_estrai and is not duplicated
 * here -- two copies of the same rule are two rules that diverge one day. Read
 * byte by byte, just as clipboard-frame.c writes it, for the same reason: on
 * ARM64 native order is little-endian and memcpy of the int would give a
 * different number. */
static unsigned long ap_dichiarata(const unsigned char *b)
{
    return ((unsigned long)b[0] << 24) | ((unsigned long)b[1] << 16) |
           ((unsigned long)b[2] << 8) | (unsigned long)b[3];
}

static void ap_chiudi_cliente(void)
{
    if (ap_cliente == INVALID_SOCKET) {
        return;
    }
    EnterCriticalSection(&ap_lucchetto);
    closesocket(ap_cliente);
    ap_cliente = INVALID_SOCKET;
    LeaveCriticalSection(&ap_lucchetto);
    /* Partial bytes from the prior connection do NOT survive across
     * connections: mixing them with the next connection's bytes would yield a
     * length spliced from two different streams -- garbage disguised as a
     * frame. */
    ap_rx_n = 0;
}

static void ap_accetta(void)
{
    SOCKET nuovo = accept(ap_ascolto, NULL, NULL);
    DWORD scadenza = AP_INVIO_MS;

    if (nuovo == INVALID_SOCKET) {
        registro_riga(REG_GUSCIO, "clipboard: accept failed (%d), staying "
                      "in listen", WSAGetLastError());
        return;
    }
    /* ONE CONNECTION AT A TIME, LAST ONE WINS. The real case is the guest app
     * restarting: its old connection can stay open on our side for a long time
     * (a vanishing guest sends no FIN), and keeping the old one would mean the
     * new guest talks to nobody -- breaking backoff reconnection, the very way
     * this feature heals itself. */
    if (ap_cliente != INVALID_SOCKET) {
        registro_riga(REG_GUSCIO, "clipboard: new connection from the guest, the "
                                  "previous one closes (the last one wins)");
        ap_chiudi_cliente();
    }
    /* Accepted connections are not inherited either, for the same reason as
     * the listener (see appunti_avvia): QEMU restarts on every retry, and an
     * inherited accepted socket inside an orphan would keep alive a connection
     * already closed on our side. */
    SetHandleInformation((HANDLE)nuovo, HANDLE_FLAG_INHERIT, 0);
    /* Set send timeout BEFORE using the socket: see AP_INVIO_MS for what it
     * prevents. */
    setsockopt(nuovo, SOL_SOCKET, SO_SNDTIMEO, (const char *)&scadenza,
               sizeof(scadenza));
    EnterCriticalSection(&ap_lucchetto);
    ap_cliente = nuovo;
    ap_assenza_detta = false;
    LeaveCriticalSection(&ap_lucchetto);
    ap_rx_n = 0;
    registro_riga(REG_GUSCIO, "clipboard: the guest connected");
}

/* Hands freshly extracted text to the window thread. */
static void ap_consegna_a_windows(const char *testo, size_t n)
{
    HWND h;

    /* GUARD 1 OF 2. If identical to what we just sent, it is the guest's echo:
     * the Windows clipboard already holds that text, and rewriting it would
     * fire WM_CLIPBOARDUPDATE and restart the loop. Stay quiet because it is
     * not an error: it is the normal case whenever the guest receives text. */
    if (ap_eco_uguale(&ap_eco_verso_guest, testo, n)) {
        return;
    }
    EnterCriticalSection(&ap_lucchetto);
    memcpy(ap_verso_windows, testo, n);
    ap_verso_windows_n = n;
    /* If the window thread has not consumed the previous handoff yet, this
     * replaces it: for a clipboard the latest value is all that matters, and
     * queuing them would show the user stale text. */
    ap_verso_windows_pronto = true;
    /* REMEMBER BEFORE WRITING, not after: writing to the clipboard triggers
     * WM_CLIPBOARDUPDATE, and the notification can arrive before this thread
     * runs again. Remembering afterward would let the loop take one spin. */
    ap_eco_ricorda(&ap_eco_dal_guest, testo, n);
    LeaveCriticalSection(&ap_lucchetto);

    /* PostMessage, not SendMessage: SendMessage would wait for the window
     * thread to finish, and if it is sitting in a modal dialog (drag-and-drop
     * opens one) the server would block with it. */
    h = finestra_handle();
    if (h) {
        PostMessageA(h, GUSCIO_MSG_APPUNTI_GUEST, 0, 0);
    }
}

static void ap_leggi(void)
{
    int letti = recv(ap_cliente, (char *)ap_rx + ap_rx_n,
                     (int)(sizeof(ap_rx) - ap_rx_n), 0);

    if (letti == 0) {
        registro_riga(REG_GUSCIO, "clipboard: the guest closed the connection");
        ap_chiudi_cliente();
        return;
    }
    if (letti == SOCKET_ERROR) {
        registro_riga(REG_GUSCIO, "clipboard: read failed (%d), the "
                      "connection closes and we go back to listening",
                      WSAGetLastError());
        ap_chiudi_cliente();
        return;
    }
    ap_rx_n += (size_t)letti;

    /* Loop rather than a single attempt: TCP is a stream, and one read can
     * contain two frames -- happens whenever two copies happen back to back.
     * Stopping at the first would leave the second in the buffer until the
     * next read, delivering stale text on the next turn.
     *
     * Buffer space cannot run out: what remains is always less than one full
     * frame, and a full frame fits by construction (see ap_rx). */
    for (;;) {
        size_t lung = 0;
        size_t usati = 0;
        int esito = ap_trama_estrai(ap_rx, ap_rx_n, ap_rx_testo,
                                    sizeof(ap_rx_testo), &lung, &usati);

        if (esito == 0) {
            return;   /* more bytes needed: wait for the next read */
        }
        if (esito < 0) {
            /* OVER THE CAP. Close, and log HOW MANY bytes: without the number,
             * someone reading the log cannot tell whether a huge file was
             * copied or the stream lost alignment. The header is definitely
             * present -- ap_trama_estrai cannot return -1 without reading it
             * -- so re-reading it for the message is safe. */
            registro_riga(REG_GUSCIO, "clipboard: the guest announced a "
                          "frame of %lu bytes, over the %lu cap: the "
                          "connection closes (refusing instead of "
                          "truncating)", ap_dichiarata(ap_rx),
                          (unsigned long)AP_TETTO_BYTE);
            ap_chiudi_cliente();
            return;
        }
        ap_consegna_a_windows(ap_rx_testo, lung);
        ap_rx_n -= usati;
        memmove(ap_rx, ap_rx + usati, ap_rx_n);
    }
}

/* Sends whatever the window thread left for the guest, if anything. */
static void ap_manda_in_attesa(void)
{
    size_t trama;
    size_t quanti;
    int mandati;

    EnterCriticalSection(&ap_lucchetto);
    if (!ap_verso_guest_pronto) {
        LeaveCriticalSection(&ap_lucchetto);
        return;
    }
    ap_verso_guest_pronto = false;
    quanti = ap_verso_guest_n;
    /* Compose the frame HERE under the lock: that copies shared text into a
     * buffer owned by this thread, so send runs WITHOUT the lock. Holding the
     * lock during send would block the window thread on the next copy for the
     * full send timeout -- bringing back the panel freeze this thread exists
     * to avoid. */
    trama = ap_trama_componi(ap_verso_guest, quanti, ap_tx, sizeof(ap_tx));
    /* Remember what is about to be sent BEFORE sending, same reason as the
     * other guard: the guest's echo can come back before this call returns. */
    ap_eco_ricorda(&ap_eco_verso_guest, ap_verso_guest, quanti);
    LeaveCriticalSection(&ap_lucchetto);

    if (trama == 0) {
        /* The cap was already checked by whoever filled the buffer, so this is
         * only reached if the two rules stopped agreeing. */
        registro_riga(REG_GUSCIO, "clipboard: %lu bytes could not be assembled "
                      "into a frame, not sent", (unsigned long)quanti);
        return;
    }
    if (ap_cliente == INVALID_SOCKET) {
        /* Dropped between when the window left the text and now. No log line:
         * whoever saw the disconnect already logged it. */
        return;
    }
    mandati = send(ap_cliente, (const char *)ap_tx, (int)trama, 0);
    if (mandati == SOCKET_ERROR || (size_t)mandati != trama) {
        /* Even a PARTIAL send closes: on a blocking socket send returns only
         * after taking everything, so reaching here means AP_INVIO_MS timed
         * out -- and afterward we do not know how many bytes left, meaning the
         * guest may hold half a header and read the next length from the wrong
         * offset. */
        registro_riga(REG_GUSCIO, "clipboard: send to the guest failed (%d), the "
                      "connection closes: half a frame would misalign "
                      "every frame after it", WSAGetLastError());
        ap_chiudi_cliente();
        return;
    }
    registro_riga(REG_GUSCIO, "clipboard: %lu bytes sent to the guest",
                  (unsigned long)quanti);
}

static DWORD WINAPI ap_thread(LPVOID arg)
{
    (void)arg;

    /* Read the flag via Interlocked like lock acquisition in drop.c: volatile
     * in C stops the compiler from caching it in a register, but is not a
     * barrier, and another thread writes this flag. */
    while (InterlockedCompareExchange(&ap_fermare, 0, 0) == 0) {
        fd_set letti;
        struct timeval scadenza;
        int pronti;

        FD_ZERO(&letti);
        FD_SET(ap_ascolto, &letti);
        if (ap_cliente != INVALID_SOCKET) {
            FD_SET(ap_cliente, &letti);
        }
        scadenza.tv_sec = 0;
        scadenza.tv_usec = AP_PASSO_MS * 1000;
        /* First arg is ignored by Winsock (which holds a socket array, not a
         * descriptor bitmask): pass 0 as documented instead of a fake computed
         * number. */
        pronti = select(0, &letti, NULL, NULL, &scadenza);
        if (pronti == SOCKET_ERROR) {
            registro_riga(REG_GUSCIO, "clipboard: select failed (%d), the server "
                          "stops. The clipboard no longer syncs, the "
                          "rest of the shell keeps working", WSAGetLastError());
            break;
        }
        if (pronti > 0) {
            /* READ BEFORE ACCEPT, and order matters: if data on the old
             * connection and a new connection arrive on the same turn,
             * accepting first would throw away bytes already received. This
             * way the old connection delivers its last word before yielding. */
            if (ap_cliente != INVALID_SOCKET && FD_ISSET(ap_cliente, &letti)) {
                ap_leggi();
            }
            if (FD_ISSET(ap_ascolto, &letti)) {
                ap_accetta();
            }
        }
        ap_manda_in_attesa();
    }
    return 0;
}

/* --- startup and shutdown ------------------------------------------------ */

bool appunti_avvia(int porta)
{
    WSADATA dati;
    struct sockaddr_in indirizzo;
    int errore;

    if (ap_acceso) {
        return true;
    }

    /* THE PORT IS COMPILED INTO THE GUEST APK, and this key alone does not
     * change it.
     *
     * WHY WE SAY SO instead of letting users discover it: the guest app calls
     * 10.0.2.2 on a constant (PORTA in ServizioAppunti.java), and if we listen
     * elsewhere it fails to connect. But a missing connection is a NORMAL case
     * -- the shell may not exist at all, when the VM starts via
     * start-android.ps1 -- so the app stays quiet on purpose, and the fault
     * would be "clipboard does not work" with not a single line anywhere.
     *
     * A knob that breaks the feature without saying so is worse than no knob:
     * here at least it says so. Changing the port requires rebuilding the APK
     * with guest/appunti-guest/build.sh and reinstalling it. */
    if (porta != AP_PORTA_APK) {
        registro_riga(REG_GUSCIO, "clipboard: porta_appunti=%d but the guest APK "
                      "calls %d, which is compiled into it: without "
                      "rebuilding it with guest/appunti-guest/build.sh and "
                      "reinstalling it, the clipboard will NOT sync and the "
                      "guest will not complain about it", porta, AP_PORTA_APK);
    }

    errore = WSAStartup(MAKEWORD(2, 2), &dati);
    if (errore != 0) {
        registro_riga(REG_GUSCIO, "clipboard: Winsock did not initialise "
                      "(%d), the shared clipboard will not work", errore);
        return false;
    }
    ap_ascolto = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ap_ascolto == INVALID_SOCKET) {
        registro_riga(REG_GUSCIO, "clipboard: socket not created (%d)",
                      WSAGetLastError());
        WSACleanup();
        return false;
    }
    memset(&indirizzo, 0, sizeof(indirizzo));
    indirizzo.sin_family = AF_INET;
    indirizzo.sin_port = htons((unsigned short)porta);
    /* 127.0.0.1 ONLY, never INADDR_ANY: the guest reaches here through the
     * emulator network (10.0.2.2 is the host seen from inside), so nothing
     * else is needed, and INADDR_ANY would expose this listener to the LAN.
     * Staying local is still a declared exposure in the spec: any other
     * process on this machine can connect too. */
    indirizzo.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    /* THE SOCKET IS NOT INHERITED -- the line that prevents this file's most
     * expensive bug.
     *
     * vm.c launches QEMU with CreateProcessA and bInheritHandles = TRUE
     * (needed for the stderr pipe). Winsock sockets are INHERITABLE handles at
     * birth, so without this line habumi-qemu.exe gets a copy of this
     * listener. While all goes well nobody notices: QEMU ignores it. You
     * notice when the shell dies badly and QEMU stays orphaned, because the
     * port stays occupied by the copy inside the orphan.
     *
     * MEASURED, which is why diagnosis went astray: netstat still shows
     * "127.0.0.1:15556 LISTENING" with the DEAD SHELL'S PID. You look up that
     * process, it is gone, and you conclude the port is stuck in an ownerless
     * TIME_WAIT. It is not: it frees the instant QEMU is killed.
     *
     * NO SO_REUSEADDR. That was the obvious-looking fix and fixes nothing,
     * MEASURED on this Windows in four cases:
     *  - real TIME_WAIT on 15556, PID 0, no live process -> bind succeeds
     *    anyway, with no options. The old comment was right: TIME_WAIT belongs
     *    to accepted connections, not the listener.
     *  - same with a half-closed connection in FIN_WAIT_2.
     *  - with a live listener, SO_REUSEADDR does not steal the port as the old
     *    comment feared: it returns 10013 instead of 10048. That makes the
     *    error worse, since 10013 does not say the port is in use.
     *  - with the orphan alive, both fail. The orphan was the cause. */
    SetHandleInformation((HANDLE)ap_ascolto, HANDLE_FLAG_INHERIT, 0);
    if (bind(ap_ascolto, (struct sockaddr *)&indirizzo,
             sizeof(indirizzo)) == SOCKET_ERROR) {
        registro_riga(REG_GUSCIO, "clipboard: cannot listen on "
                      "127.0.0.1:%d (%d), the port may be taken. The "
                      "shared clipboard stays off, the rest of the shell "
                      "starts", porta, WSAGetLastError());
        closesocket(ap_ascolto);
        ap_ascolto = INVALID_SOCKET;
        WSACleanup();
        return false;
    }
    /* Listen backlog is not the "one connection at a time" rule: ap_accetta
     * enforces that by closing the previous one. A tiny backlog here would
     * refuse a guest reconnecting right while we are reading, forcing it to
     * wait for the next backoff step. */
    if (listen(ap_ascolto, SOMAXCONN) == SOCKET_ERROR) {
        registro_riga(REG_GUSCIO, "clipboard: listen failed (%d)",
                      WSAGetLastError());
        closesocket(ap_ascolto);
        ap_ascolto = INVALID_SOCKET;
        WSACleanup();
        return false;
    }

    InitializeCriticalSection(&ap_lucchetto);
    ap_fermare = 0;
    ap_acceso = true;
    ap_thread_h = CreateThread(NULL, 0, ap_thread, NULL, 0, NULL);
    if (!ap_thread_h) {
        registro_riga(REG_GUSCIO, "clipboard: the server thread did not start "
                      "(%lu), the shared clipboard stays off",
                      GetLastError());
        ap_acceso = false;
        DeleteCriticalSection(&ap_lucchetto);
        closesocket(ap_ascolto);
        ap_ascolto = INVALID_SOCKET;
        WSACleanup();
        return false;
    }
    registro_riga(REG_GUSCIO, "clipboard: listening on 127.0.0.1:%d", porta);
    return true;
}

bool appunti_ferma(void)
{
    if (!ap_acceso) {
        return true;
    }
    InterlockedExchange(&ap_fermare, 1);
    /* WAIT for the thread instead of detaching: it writes to the log, and
     * closing the log under a thread writing to it writes to a closed FILE.
     * The wait covers the longest possible turn -- one select step plus one
     * timed-out send -- with margin. */
    if (WaitForSingleObject(ap_thread_h,
                            AP_PASSO_MS + AP_INVIO_MS + 1000) != WAIT_OBJECT_0) {
        /* Destroy NOTHING: the thread is still alive and owns the sockets and
         * the lock. Destroying a critical section another thread may hold is
         * undefined behavior, and we are exiting the process anyway -- the OS
         * frees everything. */
        registro_riga(REG_GUSCIO, "clipboard: the server thread did not "
                                  "stop in time, exiting without waiting for it "
                                  "and without closing the log");
        /* false, so the caller skips registro_chiudi: the thread is alive and
         * may be inside registro_riga past the "if (!reg_aperto)" check, which
         * sits OUTSIDE the lock -- destroying that critical section now is
         * undefined behavior. The log flushes every line, so skipping close
         * loses nothing. */
        return false;
    }
    CloseHandle(ap_thread_h);
    ap_thread_h = NULL;
    if (ap_cliente != INVALID_SOCKET) {
        closesocket(ap_cliente);
        ap_cliente = INVALID_SOCKET;
    }
    if (ap_ascolto != INVALID_SOCKET) {
        closesocket(ap_ascolto);
        ap_ascolto = INVALID_SOCKET;
    }
    ap_acceso = false;
    DeleteCriticalSection(&ap_lucchetto);
    WSACleanup();
    return true;
}

/* --- Windows side, always on the window thread --------------------------- */

void appunti_host_cambiati(void)
{
    HANDLE dati;
    const wchar_t *largo;
    int necessari;
    bool collegato;
    bool gia_detto;

    if (!ap_acceso) {
        return;
    }
    /* NON-TEXT FORMAT: SILENTLY IGNORED, by decision, not oversight.
     * WM_CLIPBOARDUPDATE fires on EVERY copy, including images or files in
     * Explorer: one log line per copy would drown out the lines that matter.
     *
     * Asking for CF_UNICODETEXT suffices: Windows synthesizes it automatically
     * when the clipboard holds CF_TEXT, so checking both finds nothing extra. */
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        return;
    }

    EnterCriticalSection(&ap_lucchetto);
    collegato = ap_cliente != INVALID_SOCKET;
    gia_detto = ap_assenza_detta;
    if (!collegato) {
        ap_assenza_detta = true;
    }
    LeaveCriticalSection(&ap_lucchetto);

    if (!collegato) {
        /* No connection: one log line and NOTHING else changes -- no dialog,
         * Windows clipboard stays what the user just copied.
         *
         * ONE line per disconnected period, not one per copy: while the VM is
         * still booting (or the guest app is absent) every Ctrl+C would log
         * one, making dozens before anyone connects. The flag resets in
         * ap_accetta, so the next disconnect logs it again. */
        if (!gia_detto) {
            registro_riga(REG_GUSCIO, "clipboard: no guest connected, what "
                          "you copy here does not reach Android. Not "
                          "repeated until the guest connects");
        }
        return;
    }

    if (!OpenClipboard(finestra_handle())) {
        /* The clipboard is a system resource only one process can open at a
         * time: a clipboard manager reading it holds it for a few ms. Do NOT
         * retry in a loop: that would wait on the window thread and freeze the
         * panel. */
        registro_riga(REG_GUSCIO, "clipboard: another application was holding "
                      "the clipboard (%lu), this copy did not reach the guest",
                      GetLastError());
        return;
    }
    dati = GetClipboardData(CF_UNICODETEXT);
    largo = dati ? (const wchar_t *)GlobalLock(dati) : NULL;
    if (!largo) {
        CloseClipboard();
        return;
    }
    /* MEASURE first, then convert: so the number logged when exceeding the cap
     * is the true byte count instead of "didn't fit". Count includes the
     * terminator, which the wire frame does not carry. */
    necessari = WideCharToMultiByte(CP_UTF8, 0, largo, -1, NULL, 0, NULL, NULL);
    if (necessari <= 1) {
        /* Empty clipboard, or failed conversion. Neither case has text to
         * send, and sending zero bytes would only clear the guest clipboard. */
        GlobalUnlock(dati);
        CloseClipboard();
        return;
    }
    if (necessari - 1 > AP_TETTO_BYTE) {
        registro_riga(REG_GUSCIO, "clipboard: the copied text is %lu bytes, "
                      "over the %lu cap: it was NOT sent to the guest (refusing "
                      "instead of truncating, because text cut in "
                      "half is not visible)", (unsigned long)(necessari - 1),
                      (unsigned long)AP_TETTO_BYTE);
        GlobalUnlock(dati);
        CloseClipboard();
        return;
    }

    EnterCriticalSection(&ap_lucchetto);
    WideCharToMultiByte(CP_UTF8, 0, largo, -1, ap_verso_guest, necessari,
                        NULL, NULL);
    /* GUARD 2 OF 2. If identical to the last text RECEIVED from the guest,
     * this notification is from our own clipboard write: sending it back would
     * reopen the loop. The only side effect is that manually re-copying the
     * exact same text does not re-send it, invisible because the guest already
     * has it. */
    if (ap_eco_uguale(&ap_eco_dal_guest, ap_verso_guest,
                      (size_t)(necessari - 1))) {
        LeaveCriticalSection(&ap_lucchetto);
        GlobalUnlock(dati);
        CloseClipboard();
        return;
    }
    ap_verso_guest_n = (size_t)(necessari - 1);
    ap_verso_guest_pronto = true;
    LeaveCriticalSection(&ap_lucchetto);

    GlobalUnlock(dati);
    CloseClipboard();
}

void appunti_guest_arrivato(void)
{
    HGLOBAL blocco = NULL;
    wchar_t *dove;
    int caratteri;
    size_t byte = 0;

    if (!ap_acceso) {
        return;
    }
    EnterCriticalSection(&ap_lucchetto);
    if (!ap_verso_windows_pronto) {
        /* Two frames in one read post two messages, and the first call already
         * delivered the latest value: not an error, just the cost of keeping a
         * single handoff slot instead of a queue. */
        LeaveCriticalSection(&ap_lucchetto);
        return;
    }
    ap_verso_windows_pronto = false;
    byte = ap_verso_windows_n;
    caratteri = MultiByteToWideChar(CP_UTF8, 0, ap_verso_windows, (int)byte,
                                    NULL, 0);
    if (caratteri > 0) {
        /* GMEM_MOVEABLE, not GMEM_FIXED: the clipboard REQUIRES a moveable
         * handle; with a fixed block SetClipboardData succeeds yet the pasting
         * application receives garbage. */
        blocco = GlobalAlloc(GMEM_MOVEABLE,
                             ((size_t)caratteri + 1) * sizeof(wchar_t));
        if (blocco) {
            dove = (wchar_t *)GlobalLock(blocco);
            if (dove) {
                MultiByteToWideChar(CP_UTF8, 0, ap_verso_windows, (int)byte,
                                    dove, caratteri);
                /* We add the terminator: the frame does not carry it and
                 * CF_UNICODETEXT requires it. Without it, the pasting app
                 * reads past the end until hitting two zeros by chance. */
                dove[caratteri] = L'\0';
                GlobalUnlock(blocco);
            } else {
                GlobalFree(blocco);
                blocco = NULL;
            }
        }
    }
    LeaveCriticalSection(&ap_lucchetto);

    if (!blocco) {
        registro_riga(REG_GUSCIO, "clipboard: the %lu bytes from the guest could "
                      "not be prepared for the Windows clipboard",
                      (unsigned long)byte);
        return;
    }
    if (!OpenClipboard(finestra_handle())) {
        registro_riga(REG_GUSCIO, "clipboard: another application was holding "
                      "the clipboard (%lu), the guest text was not "
                      "pasted", GetLastError());
        GlobalFree(blocco);
        return;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, blocco)) {
        registro_riga(REG_GUSCIO, "clipboard: SetClipboardData failed (%lu), the "
                      "guest text was not pasted", GetLastError());
        CloseClipboard();
        /* Free only here: once SetClipboardData succeeds the SYSTEM owns the
         * block, and freeing it would be a double-free exploding later inside
         * another app when it pastes. */
        GlobalFree(blocco);
        return;
    }
    CloseClipboard();
    registro_riga(REG_GUSCIO, "clipboard: %lu bytes from the guest into the "
                  "Windows clipboard", (unsigned long)byte);
}
