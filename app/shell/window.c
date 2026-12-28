/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full text
 * is in the LICENSE file at the root of this repository.
 */

/* window.c -- the shell window: phases, hardware buttons, activity log.
 *
 * Three zones top to bottom, and why each exists:
 *   PHASES, because otherwise for a hundred seconds nothing shows and a slow
 *     boot looks indistinguishable from a broken one;
 *   hardware BUTTONS, because power, volume, home, back, and recents have no
 *     other way to be pressed on a device without physical keys;
 *   LOG, because when something goes wrong the reason is almost always in a
 *     serial line that would otherwise sit in a file nobody opens.
 *
 * WHY AN EDIT CONTROL AND NOT A LIST: text selection and copying come for
 * free, which is what you want with an error line. A ListView would be
 * prettier and less useful. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shellapi.h>   /* DragAcceptFiles, DragQueryFileA, DragFinish */
#include <commctrl.h>
#include "shell.h"
#include "compact-layout.h"
#include "fullscreen.h"
#include "app-library.h"

#define FIN_CLASSE   "HabumiShell"
#define FIN_LARGHEZZA 760
#define FIN_ALTEZZA   520
#define FIN_TIMER     1
#define FIN_BARRA     36
#define FIN_MENU      1100
#define FIN_LOG       1101
#define FIN_ADATTA    1102
#define FIN_FULLSCREEN 1103

/* POSITION CONSTANTS, all at 96 DPI and all here. Previously they lived twice
 * -- once in control creation and once in the WM_SIZE handler -- with values
 * that already disagreed: creation used FIN_LARGHEZZA - 40 for panel width
 * while WM_SIZE used w - 20. With scaling added, two copies would become two
 * different layouts at different DPIs, and the symptom (controls jumping on
 * first resize) would not name the cause. From here on fin_disponi alone
 * decides positions. */
#define FIN_MARGINE    10
#define FIN_TITOLO_Y   10
#define FIN_TITOLO_H   22
#define FIN_FASI_Y     36
#define FIN_FASI_H     28
#define FIN_BOT_Y      72
#define FIN_BOT_W      70
#define FIN_BOT_H      28
#define FIN_BOT_PASSO  76
/* Vertical gap between two button rows when width is not enough to keep them
 * on one. See fin_disponi. */
#define FIN_BOT_GAP     5
#define FIN_LOG_LABEL_H 18
#define FIN_LOG_TOP_GAP  5
#define FIN_LOG_TEXT_GAP 2
/* Font size at 96 DPI. 12 pixels is the character height of 9 pt Segoe UI,
 * Windows' default UI font. */
#define FIN_FONT_PX    12

/* Two DISTINCT constants on purpose: merging them is the exact bug this
 * comment exists to prevent.
 *
 * FIN_LOG_TETTO is the HARD cap set on the EDIT control via EM_SETLIMITTEXT.
 * Without an explicit limit a Win32 EDIT accepts only 30000 chars by default:
 * past that, it silently rejects every EM_REPLACESEL with no error. Yet an
 * Android boot produces FAR more than 30000 chars of serial -- MEASURED:
 * 201344 in one boot -- so we raise it.
 *
 * FIN_LOG_TRONCA is the application threshold: when panel text exceeds it,
 * finestra_passo frees space from the head BEFORE the control's cap is hit.
 *
 * A previous fix tied both to the SAME macro. With one value,
 * GetWindowTextLengthA can NEVER exceed the control cap, so
 * "len > FIN_LOG_TRONCA" is NEVER true: truncation becomes dead code. The
 * symptom is worse than a stuck panel: registro_nuove marks lines delivered
 * as soon as it copies them into the buffer, so lines arriving after control
 * saturation are LOST forever, not merely delayed. A test writing less than
 * the cap never catches it, because it never exercises the truncation branch.
 *
 * The margin between the two constants must hold an entire finestra_passo
 * chunk (the 8192-byte buffer) between threshold checks: too tight a margin
 * would reproduce the same bug more rarely. Do NOT merge these two macros,
 * not even to "simplify": that caused the bug the first time and the second. */
#define FIN_LOG_TRONCA 400000
#define FIN_LOG_TETTO  (FIN_LOG_TRONCA + 65536)

/* AN UPPERCASE COMMENT WAS NOT ENOUGH: this distinction was broken TWICE, the
 * second time by a fix that thought it was cleaning up by tying both macros
 * to one value. With FIN_LOG_TETTO == FIN_LOG_TRONCA (or too close)
 * GetWindowTextLengthA can NEVER pass FIN_LOG_TRONCA before the EDIT silently
 * rejects every EM_REPLACESEL beyond its cap: "len > FIN_LOG_TRONCA" becomes
 * dead code, and lines after saturation are LOST forever (not just delayed),
 * since registro_nuove marks them delivered as soon as it copies them. The
 * margin (8192, matching finestra_passo's 8192-byte buffer) must hold a full
 * finestra_passo chunk between threshold checks. This is a COMPILE-TIME
 * assertion on purpose: a comment is read only if looked for, a
 * _Static_assert enforces itself on the first build. */
_Static_assert(FIN_LOG_TETTO > FIN_LOG_TRONCA + 8192,
               "FIN_LOG_TETTO deve stare almeno 8192 sopra FIN_LOG_TRONCA, o "
               "il troncamento del pannello diventa codice morto e le righe "
               "di seriale arrivate dopo la saturazione del controllo EDIT "
               "vengono perse in silenzio invece che solo ritardate");

/* Config is needed for drag-and-drop: rilascio_avvia needs the adb port. Keep
 * the pointer rather than copying because in the shell Config lives as long as
 * the program -- a requirement, not convenience: the drop thread retains this
 * pointer and uses it minutes after wndproc returns. */
static const Config *fin_config;
static HWND fin_hwnd;
static FullscreenState fin_fullscreen;
static HWND fin_titolo;
static HWND fin_fasi;
static HWND fin_log_label;
static HWND fin_log;
static HWND fin_vista;
static HWND fin_more, fin_log_finestra, fin_tooltips;
static char fin_avviso[256];
static bool fin_catturando;
static int fin_guest_w, fin_guest_h;
static void fin_disponi(int w, int a, UINT dpi);
static void fin_adatta(bool iniziale);
static void fin_menu_mostra(void);
static void fin_apri_log(void);
static HWND fin_bottoni[9];
static char fin_testo_fasi[512];
static DWORD fin_ora_avvio;
static HFONT fin_font_ui;
static HFONT fin_font_titolo;
static HFONT fin_font_log;
static UINT fin_dpi;
static HBRUSH fin_brush_sfondo;
static COLORREF fin_colore_sfondo;
static COLORREF fin_colore_testo;
static COLORREF fin_colore_log;
static bool fin_tema_scuro;
static bool fin_contrasto_alto;
static HMODULE fin_dwm_modulo;

typedef HRESULT (WINAPI *FinDwmSetWindowAttribute)(HWND, DWORD,
                                                    LPCVOID, DWORD);

/* The setting is read without modifying it: if unavailable, default to light
 * theme. High contrast takes priority and keeps Windows' chosen colors,
 * including window and text colors. */
static void fin_aggiorna_tema(void)
{
    DWORD chiaro = 1;
    DWORD byte = sizeof(chiaro);
    HIGHCONTRASTW contrasto = {0};
    bool alto_contrasto;
    bool scuro;
    HBRUSH nuovo;

    if (RegGetValueW(HKEY_CURRENT_USER,
                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL,
                 &chiaro, &byte) != ERROR_SUCCESS) {
        chiaro = 1;
    }
    contrasto.cbSize = sizeof(contrasto);
    alto_contrasto = SystemParametersInfoW(SPI_GETHIGHCONTRAST,
                                           sizeof(contrasto), &contrasto, 0) &&
                     (contrasto.dwFlags & HCF_HIGHCONTRASTON) != 0;
    scuro = chiaro == 0;

    fin_contrasto_alto = alto_contrasto;
    fin_tema_scuro = scuro && !alto_contrasto;
    if (alto_contrasto) {
        fin_colore_sfondo = GetSysColor(COLOR_WINDOW);
        fin_colore_testo = GetSysColor(COLOR_WINDOWTEXT);
        fin_colore_log = fin_colore_testo;
    } else if (fin_tema_scuro) {
        fin_colore_sfondo = RGB(32, 32, 32);
        fin_colore_testo = RGB(242, 242, 242);
        fin_colore_log = RGB(220, 220, 220);
    } else {
        fin_colore_sfondo = GetSysColor(COLOR_WINDOW);
        fin_colore_testo = GetSysColor(COLOR_WINDOWTEXT);
        fin_colore_log = fin_colore_testo;
    }

    nuovo = CreateSolidBrush(fin_colore_sfondo);
    if (nuovo) {
        HBRUSH vecchio = fin_brush_sfondo;
        fin_brush_sfondo = nuovo;
        if (vecchio) {
            DeleteObject(vecchio);
        }
    }

    if (fin_hwnd) {
        FinDwmSetWindowAttribute setta;
        BOOL scuro_titolo = fin_tema_scuro ? TRUE : FALSE;

        if (!fin_dwm_modulo) {
            fin_dwm_modulo = LoadLibraryExW(L"dwmapi.dll", NULL,
                                            LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
        setta = fin_dwm_modulo ? (FinDwmSetWindowAttribute)
            GetProcAddress(fin_dwm_modulo, "DwmSetWindowAttribute") : NULL;
        if (setta) {
            /* DWMWA_USE_IMMERSIVE_DARK_MODE is 20 on supported Windows versions.
             * Dynamic lookup keeps the shell launchable even without DWM. */
            setta(fin_hwnd, 20, &scuro_titolo, sizeof(scuro_titolo));
            if (fin_log_finestra) { setta(fin_log_finestra, 20, &scuro_titolo, sizeof(scuro_titolo)); }
        }
        InvalidateRect(fin_hwnd, NULL, TRUE);
        if (fin_more) { InvalidateRect(fin_more, NULL, TRUE); }
        if (fin_titolo) InvalidateRect(fin_titolo, NULL, TRUE);
        if (fin_fasi) InvalidateRect(fin_fasi, NULL, TRUE);
        if (fin_log_label) InvalidateRect(fin_log_label, NULL, TRUE);
        {
            size_t i;
            for (i = 0; i < sizeof(fin_bottoni) / sizeof(fin_bottoni[0]); i++) {
                if (fin_bottoni[i]) InvalidateRect(fin_bottoni[i], NULL, TRUE);
            }
        }
        if (fin_log) {
            InvalidateRect(fin_log, NULL, TRUE);
        }
    }
}

static const struct {
    int id;
    const char *etichetta;
} fin_elenco[] = {
    { ID_POWER,    "Power"   },
    { ID_VOL_SU,   "Vol +"   },
    { ID_VOL_GIU,  "Vol -"   },
    { ID_HOME,     "Home"    },
    { ID_BACK,     "Back"    },
    { ID_RECENTI,  "Recents" },
    { ID_RUOTA,    "Rotate"  },
    { ID_TASTI,    "Keys"    },
    { ID_VARIANTE, "Variant" },
};

/* Elapsed time is not ornament: it separates "slow" from "broken". A kernel
 * booting in 18 s and one in 90 s produce the same line without the number. */
void finestra_fase(const char *nome, const char *esito)
{
    char aggiunta[128];
    DWORD ms = (DWORD)GetTickCount64() - fin_ora_avvio;

    snprintf(aggiunta, sizeof(aggiunta), "%s: %s (%lu.%lu s)", nome, esito,
             ms / 1000, (ms % 1000) / 100);
    if (fin_testo_fasi[0]) {
        strncat(fin_testo_fasi, "    ",
                sizeof(fin_testo_fasi) - strlen(fin_testo_fasi) - 1);
    }
    strncat(fin_testo_fasi, aggiunta,
            sizeof(fin_testo_fasi) - strlen(fin_testo_fasi) - 1);
    if (fin_fasi) {
        /* The window shows the current outcome; full history stays in the
         * buffer so phase collection does not change. */
        SetWindowTextA(fin_fasi, aggiunta);
    }
    if (fin_vista) {
        const char *title = "Habumi - Starting Android";
        if (!strcmp(esito, "ready")) { title = "Habumi"; }
        else if (!strcmp(nome, "shutdown")) { title = "Habumi - Shutting down"; }
        else if (!strcmp(nome, "variant")) { title = "Habumi - Switching Android variant"; }
        else if (!strcmp(esito, "FAILED")) { title = "Habumi - Startup failed"; }
        else if (!strcmp(nome, "QEMU")) { title = "Habumi - Stopped"; }
        SetWindowTextA(fin_hwnd, title);
    }
}

void finestra_bottoni(bool attivi)
{
    size_t i;

    for (i = 0; i < sizeof(fin_bottoni) / sizeof(fin_bottoni[0]); i++) {
        if (fin_bottoni[i]) {
            EnableWindow(fin_bottoni[i], attivi ? TRUE : FALSE);
        }
    }
}

/* The VARIANT button alone, split from the other eight for a reason found in
 * the field: the others all go through adb and do nothing without a live
 * Android, whereas switching variant does NOT need adb -- it stops the VM,
 * swaps images, and restarts. Disabling it with the others greyed it out in
 * the one case where it truly matters, i.e., when boot failed and the user
 * wants to try the other image. Anyone stuck there had no path left except
 * editing config.txt.
 *
 * It stays disabled DURING a variant switch, intentionally: a second click
 * while the first is in flight is exactly what must be blocked. */
void finestra_bottone_variante(bool attivo)
{
    size_t i;

    for (i = 0; i < sizeof(fin_elenco) / sizeof(fin_elenco[0]); i++) {
        if (fin_elenco[i].id == ID_VARIANTE && fin_bottoni[i]) {
            EnableWindow(fin_bottoni[i], attivo ? TRUE : FALSE);
            return;
        }
    }
}

/* Writes ONLY the label: on/off state is a main.c decision (see the comment
 * on ID_HOTKEY_TASTI there); this function merely displays it, as
 * finestra_fase does for boot phases. */
void finestra_bottone_tasti(bool accesa)
{
    size_t i;

    for (i = 0; i < sizeof(fin_elenco) / sizeof(fin_elenco[0]); i++) {
        if (fin_elenco[i].id == ID_TASTI) {
            if (fin_bottoni[i]) {
                SetWindowTextA(fin_bottoni[i], accesa ? "Keys On" : "Keys");
            }
            return;
        }
    }
}

void finestra_passo(void)
{
    char buf[8192];
    int n;

    /* The log file keeps recording; no hidden control to update. */
    if (!fin_log) { return; }

    n = registro_nuove(buf, sizeof(buf));
    while (n > 0) {
        int len = GetWindowTextLengthA(fin_log);

        /* The EDIT control has a practical limit: past a few hundred thousand
         * chars it becomes slow to scroll. Truncate from the head instead of
         * slowing down, because what matters is always at the bottom.
         *
         * Mark the cut with a line instead of doing it silently: a panel that
         * drops its head without saying so looks more complete than it is, and
         * anyone opening it to debug deserves to know the start of the session
         * is gone rather than inferring it from a gap in timestamps. Cost: one
         * extra line per truncation, rare in practice (needs a long session to
         * hit the threshold). */
        if (len > FIN_LOG_TRONCA) {
            static const char marcatore[] =
                "[shell] (older log lines were discarded)\r\n";

            SendMessageA(fin_log, EM_SETSEL, 0, 200000);
            SendMessageA(fin_log, EM_REPLACESEL, FALSE, (LPARAM)marcatore);
            len = GetWindowTextLengthA(fin_log);
        }
        SendMessageA(fin_log, EM_SETSEL, (WPARAM)len, (LPARAM)len);
        SendMessageA(fin_log, EM_REPLACESEL, FALSE, (LPARAM)buf);
        SendMessageA(fin_log, EM_SCROLLCARET, 0, 0);
        n = registro_nuove(buf, sizeof(buf));
    }
}

HWND finestra_handle(void)
{
    return fin_hwnd;
}

/* THE FONT MUST SCALE WITH THE CONTROLS, or they grow while text does not:
 * big buttons with tiny labels in the middle, the opposite of this work's
 * goal.
 *
 * NEGATIVE height, not positive: in LOGFONT negative height is character
 * height, positive is cell height (characters plus leading). Mixing them gives
 * two different sizes for the same number, making text smaller than asked with
 * nothing saying why.
 *
 * TWO fonts, not one: the log panel shows serial lines, where column alignment
 * carries information (timestamp, level, tag). A proportional font breaks that
 * alignment and hurts readability, while for phases and buttons a proportional
 * font matches the rest of Windows. Costs one extra HFONT and DeleteObject. */
static HFONT fin_crea_font(UINT dpi, const wchar_t *nome, int peso)
{
    return CreateFontW(-dpi_scala(FIN_FONT_PX, dpi), 0, 0, 0, peso, FALSE,
                       FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, nome);
}

/* Lays out controls inside a w x a client area at the given DPI.
 *
 * SINGLE function knowing the position constants: creation, WM_SIZE, and
 * WM_DPICHANGED all call it. That also makes WM_DPICHANGED nearly free -- the
 * handler has no layout of its own, it reuses this.
 *
 * IDEMPOTENT: calling it twice with the same arguments just runs two rounds of
 * MoveWindow. Necessary because WM_DPICHANGED calls it after a SetWindowPos
 * that may itself have sent a WM_SIZE that already called it. */
static void fin_bordi(UINT dpi, int *width, int *height)
{
    typedef BOOL (WINAPI *AdjustDpi)(LPRECT, DWORD, BOOL, DWORD, UINT);
    AdjustDpi adjust = (AdjustDpi)(void *)GetProcAddress(GetModuleHandleA("user32.dll"),
                                                       "AdjustWindowRectExForDpi");
    RECT r = {0, 0, 100, 100};
    DWORD style = (DWORD)GetWindowLongPtrA(fin_hwnd, GWL_STYLE);
    DWORD ex = (DWORD)GetWindowLongPtrA(fin_hwnd, GWL_EXSTYLE);
    if (adjust) { adjust(&r, style, FALSE, ex, dpi); }
    else { AdjustWindowRectEx(&r, style, FALSE, ex); }
    *width = r.right - r.left - 100;
    *height = r.bottom - r.top - 100;
}

static void fin_adatta(bool iniziale)
{
    if(fin_fullscreen.active)return;
    MONITORINFO monitor = {.cbSize = sizeof(monitor)};
    RECT current, client;
    int bx, by;
    if (!fin_vista || !GetWindowRect(fin_hwnd, &current) ||
        !GetClientRect(fin_hwnd, &client) ||
        !GetMonitorInfoA(MonitorFromWindow(fin_hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) { return; }
    UINT dpi = dpi_di_finestra(fin_hwnd);
    int rail = dpi_scala(FIN_BARRA, dpi);
    fin_bordi(dpi, &bx, &by);
    int maxw = monitor.rcWork.right - monitor.rcWork.left - bx;
    int maxh = monitor.rcWork.bottom - monitor.rcWork.top - by;
    if (iniziale) {
        maxw = maxw * 9 / 10;
        maxh = maxh * 4 / 5;
    } else {
        int longedge = client.right - rail > client.bottom ? client.right - rail : client.bottom;
        int desired_w = fin_guest_w >= fin_guest_h ? longedge + rail :
                        (int)((int64_t)longedge * fin_guest_w / fin_guest_h) + rail;
        int desired_h = fin_guest_w >= fin_guest_h ?
                        (int)((int64_t)longedge * fin_guest_h / fin_guest_w) : longedge;
        if (desired_w < maxw) { maxw = desired_w; }
        if (desired_h < maxh) { maxh = desired_h; }
    }
    CompatSize fit = compat_fit(fin_guest_w, fin_guest_h, maxw, maxh, rail);
    if (!fit.width || !fit.height) { return; }
    if (IsZoomed(fin_hwnd)) { ShowWindow(fin_hwnd, SW_RESTORE); }
    int x = current.left, y = current.top;
    if (x + fit.width + bx > monitor.rcWork.right) { x = monitor.rcWork.right - fit.width - bx; }
    if (y + fit.height + by > monitor.rcWork.bottom) { y = monitor.rcWork.bottom - fit.height - by; }
    if (x < monitor.rcWork.left) { x = monitor.rcWork.left; }
    if (y < monitor.rcWork.top) { y = monitor.rcWork.top; }
    SetWindowPos(fin_hwnd, NULL, x, y, fit.width + bx, fit.height + by,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

void finestra_schermo(int width, int height)
{
    if (!fin_vista || width < 1 || height < 1) { return; }
    bool changed = (int64_t)width * fin_guest_h != (int64_t)height * fin_guest_w;
    fin_guest_w = width;
    fin_guest_h = height;
    if (changed) { fin_adatta(false); }
}

static void fin_disponi(int w, int a, UINT dpi)
{
    int m = dpi_scala(FIN_MARGINE, dpi);
    int bw = dpi_scala(FIN_BOT_W, dpi);
    int bh = dpi_scala(FIN_BOT_H, dpi);
    int passo = dpi_scala(FIN_BOT_PASSO, dpi);
    int gap = dpi_scala(FIN_BOT_GAP, dpi);
    int bot_y = dpi_scala(FIN_BOT_Y, dpi);
    int x = m;
    int riga = 0;
    int etichetta_log_y;
    int log_y;
    size_t i;

    /* RETURN ON A DEGENERATE CLIENT, not generic caution: MINIMIZING the
     * window sends WM_SIZE with 0,0. Without this return every MoveWindow
     * would get negative widths (w - 2 * m with w = 0 is -20), shrinking
     * controls to nothing, where they would stay on restore until resized by
     * hand: "I minimized and the window came back blank", looking like a
     * drawing bug rather than multiplying by zero. */
    if (w <= 0 || a <= 0) {
        return;
    }

    /* Recreate the font only when DPI actually changes: WM_SIZE fires on every
     * pixel of border drag, and creating two HFONTs each time would burn GDI
     * handles for no reason. */
    if (dpi != fin_dpi || !fin_font_ui) {
        HFONT vecchio_ui = fin_font_ui;
        HFONT vecchio_titolo = fin_font_titolo;
        HFONT vecchio_log = fin_font_log;

        fin_font_ui = fin_crea_font(dpi, L"Segoe UI", FW_NORMAL);
        fin_font_titolo = fin_crea_font(dpi, L"Segoe UI", FW_SEMIBOLD);
        fin_font_log = fin_crea_font(dpi, L"Consolas", FW_NORMAL);
        if (fin_titolo) {
            SendMessageW(fin_titolo, WM_SETFONT,
                         (WPARAM)fin_font_titolo, TRUE);
        }
        if (fin_fasi) {
            SendMessageW(fin_fasi, WM_SETFONT, (WPARAM)fin_font_ui, TRUE);
        }
        if (fin_log_label) {
            SendMessageW(fin_log_label, WM_SETFONT,
                         (WPARAM)fin_font_ui, TRUE);
        }
        for (i = 0; i < sizeof(fin_bottoni) / sizeof(fin_bottoni[0]); i++) {
            if (fin_bottoni[i]) {
                SendMessageW(fin_bottoni[i], WM_SETFONT,
                             (WPARAM)fin_font_ui, TRUE);
            }
        }
        if (fin_log) {
            SendMessageW(fin_log, WM_SETFONT, (WPARAM)fin_font_log, TRUE);
        }
        /* AFTER WM_SETFONT of the new font, not before: destroying a font
         * still held by a control would let it paint with a dead handle. And
         * destroy it instead of leaking: two HFONTs per DPI change are a real
         * if slow GDI handle leak. */
        if (vecchio_ui) {
            DeleteObject(vecchio_ui);
        }
        if (vecchio_titolo) {
            DeleteObject(vecchio_titolo);
        }
        if (vecchio_log) {
            DeleteObject(vecchio_log);
        }
        fin_dpi = dpi;
    }

    if (fin_titolo) {
        MoveWindow(fin_titolo, m, dpi_scala(FIN_TITOLO_Y, dpi), w - 2 * m,
                   dpi_scala(FIN_TITOLO_H, dpi), TRUE);
    }
    if (fin_vista) {
        const int rapidi[] = {ID_BACK, ID_HOME, ID_RECENTI, ID_RUOTA};
        CompatLayout area = compat_layout(w, a, dpi_scala(FIN_BARRA, dpi));
        int lato = dpi_scala(32, dpi);
        MoveWindow(fin_vista, 0, 0, area.view_width, area.view_height, TRUE);
        sessione_area(area.view_width, area.view_height);
        for (i = 0; i < sizeof(fin_bottoni) / sizeof(fin_bottoni[0]); i++) {
            bool visibile = false;
            for (unsigned j = 0; j < sizeof(rapidi) / sizeof(rapidi[0]); j++) {
                if (fin_elenco[i].id == rapidi[j]) {
                    MoveWindow(fin_bottoni[i], area.rail_x + dpi_scala(2, dpi),
                               dpi_scala(4, dpi) + j * (lato + dpi_scala(4, dpi)),
                               lato, lato, TRUE);
                    visibile = true;
                }
            }
            ShowWindow(fin_bottoni[i], visibile ? SW_SHOW : SW_HIDE);
        }
        MoveWindow(fin_more, area.rail_x + dpi_scala(2, dpi),
                   dpi_scala(4, dpi) + 4 * (lato + dpi_scala(4, dpi)), lato, lato, TRUE);
        return;
    }
    if (fin_fasi) {
        MoveWindow(fin_fasi, m, dpi_scala(FIN_FASI_Y, dpi), w - 2 * m,
                   dpi_scala(FIN_FASI_H, dpi), TRUE);
    }
    /* BUTTONS WRAP instead of leaving view. Nine buttons at pitch 100 want
     * 910 reference pixels, 1820 at 200%: narrowing the window below that on a
     * single row pushes the last buttons past the right edge where they are
     * unreachable -- and "power" and "home" have no other way to be pressed on
     * a device without physical keys, so this is not cosmetic.
     *
     * Wrap only if something is already on the row (x > m): if the window is
     * narrower than ONE button, wrapping every button would make seven
     * out-of-bounds rows instead of one clipped row, which is worse. Accept
     * overflow then: the window is narrower than its minimum content and no
     * layout is right. */
    for (i = 0; i < sizeof(fin_bottoni) / sizeof(fin_bottoni[0]); i++) {
        if (!fin_bottoni[i]) {
            continue;
        }
        if (x > m && x + bw > w - m) {
            x = m;
            riga++;
        }
        MoveWindow(fin_bottoni[i], x, bot_y + riga * (bh + gap), bw, bh, TRUE);
        x += passo;
    }

    /* Label and log follow the toolbar: with extra rows the panel always stays
     * beneath the controls. */
    etichetta_log_y = bot_y + (riga + 1) * bh + riga * gap +
                      m + dpi_scala(FIN_LOG_TOP_GAP, dpi);
    log_y = etichetta_log_y + dpi_scala(FIN_LOG_LABEL_H, dpi) +
            dpi_scala(FIN_LOG_TEXT_GAP, dpi);
    if (fin_log_label) {
        MoveWindow(fin_log_label, m, etichetta_log_y, w - 2 * m,
                   dpi_scala(FIN_LOG_LABEL_H, dpi), TRUE);
    }
    if (fin_log) {
        int h = a - log_y - m;

        /* Do not pass a negative or zero height to MoveWindow: when squeezed
         * smaller than the buttons the panel does not fit, and asking for a
         * negative height is a silent error. Zero is the only honest value:
         * the panel disappears and returns once there is room. */
        MoveWindow(fin_log, m, log_y, w - 2 * m, h > 0 ? h : 0, TRUE);
    }
}

/* A file dropped on the window: receive the gesture, show the dialog, and
 * nothing else. Decisions live in drop.c -- classify, measure, format text,
 * execute -- because here we must not know adb, push, or install: window.c
 * must not become the file that knows everything.
 *
 * Piano sits on the stack: ~8.6 KB, fits in wndproc without malloc. */
static void fin_rilascio(HDROP drop)
{
    Piano piano;
    char messaggio[1024];

    if (!rilascio_prepara(drop, &piano)) {
        /* Nothing to do, and the reason is already in the log: do not add a
         * second line saying the same thing worse. */
        return;
    }
    if (rilascio_messaggio(messaggio, sizeof(messaggio), &piano) == 0) {
        return;
    }
    /* MB_DEFBUTTON2 puts the default on Cancel: a distracted Enter must not
     * install or copy anything. */
    if (MessageBoxA(fin_hwnd, messaggio, "Habumi",
                    MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) {
        registro_riga(REG_GUSCIO, "drop: cancelled");
        return;
    }
    /* State is read by who knows it: vm_stato() lives here, not in drop.c, so
     * drop.c stays independent of the state machine and testable without
     * linking it. */
    rilascio_avvia(fin_config, &piano, vm_stato());
}

/* Handler for shell messages: registered by main.c right after finestra_apri.
 * NULL until then, and none can arrive in that window -- they are posted by
 * this same wndproc, or by a thread main.c has not started yet. */
static FinMsgGuscio fin_msg_guscio;

void finestra_messaggi_guscio(FinMsgGuscio f)
{
    fin_msg_guscio = f;
}

/* Minimal translation for window controls: caller invokes it before
 * DispatchMessage in both loops of main.c. */
bool finestra_tastiera(const MSG *msg)
{
    HWND fuoco;
    size_t i;

    if (!msg || msg->message != WM_KEYDOWN || !fin_hwnd ||
        (msg->hwnd != fin_hwnd && !IsChild(fin_hwnd, msg->hwnd)) ||
        (GetKeyState(VK_CONTROL) & 0x8000) ||
        (GetKeyState(VK_MENU) & 0x8000)) {
        return false;
    }

    fuoco = GetFocus();
    /* Guest messages are not navigation between shell controls. */
    if (fin_vista && IsChild(fin_vista, msg->hwnd)) { return false; }
    if (msg->wParam == VK_TAB) {
        HWND prossimo = GetNextDlgTabItem(fin_hwnd, fuoco,
                              (GetKeyState(VK_SHIFT) & 0x8000) != 0);

        if (!prossimo) {
            return false;
        }
        SetFocus(prossimo);
        return true;
    }

    if (msg->wParam == VK_RETURN) {
        if (fuoco == fin_more && fin_more) {
            if (!(msg->lParam & (1L << 30))) { PostMessageA(fin_more, BM_CLICK, 0, 0); }
            return true;
        }
        for (i = 0; i < sizeof(fin_bottoni) / sizeof(fin_bottoni[0]); i++) {
            if (fuoco == fin_bottoni[i] && fin_bottoni[i] &&
                IsWindowEnabled(fin_bottoni[i])) {
                if (!(msg->lParam & (1L << 30))) {
                    PostMessageA(fin_bottoni[i], BM_CLICK, 0, 0);
                }
                return true;
            }
        }
    }
    return false;
}

/* Buttons stay standard BUTTON controls for naming and WM_COMMAND. Manual
 * drawing keeps fill, press, disabled state, and focus visible. */
static void fin_disegna_icona(const DRAWITEMSTRUCT *d)
{
    RECT r = d->rcItem;
    int saved = SaveDC(d->hDC);
    if (!saved) { return; }
    UINT dpi = dpi_di_finestra(d->hwndItem);
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    int s = dpi_scala(5, dpi), dot = dpi_scala(1, dpi);
    COLORREF color = IsWindowEnabled(d->hwndItem) ? fin_colore_testo : GetSysColor(COLOR_GRAYTEXT);
    FillRect(d->hDC, &r, (d->itemState & ODS_SELECTED)
             ? GetSysColorBrush(COLOR_3DSHADOW) : fin_brush_sfondo);
    HPEN pen = CreatePen(PS_SOLID, dpi_scala(1, dpi), color);
    HBRUSH brush = CreateSolidBrush(color);
    if (!pen || !brush) {
        RestoreDC(d->hDC, saved);
        if (pen) { DeleteObject(pen); }
        if (brush) { DeleteObject(brush); }
        return;
    }
    SelectObject(d->hDC, pen);
    SelectObject(d->hDC, GetStockObject(NULL_BRUSH));
    switch (d->CtlID) {
    case ID_BACK:
        MoveToEx(d->hDC, cx + s/2, cy - s, NULL);
        LineTo(d->hDC, cx - s/2, cy);
        LineTo(d->hDC, cx + s/2, cy + s);
        break;
    case ID_HOME:
        Ellipse(d->hDC, cx - s, cy - s, cx + s, cy + s);
        break;
    case ID_RECENTI:
        RoundRect(d->hDC, cx - s, cy - s, cx + s, cy + s, dot * 2, dot * 2);
        break;
    case ID_RUOTA:
        MoveToEx(d->hDC, cx - s, cy, NULL);
        LineTo(d->hDC, cx - s, cy - s);
        LineTo(d->hDC, cx + s, cy - s);
        LineTo(d->hDC, cx + s - s/2, cy - s - s/2);
        MoveToEx(d->hDC, cx + s, cy, NULL);
        LineTo(d->hDC, cx + s, cy + s);
        LineTo(d->hDC, cx - s, cy + s);
        LineTo(d->hDC, cx - s + s/2, cy + s + s/2);
        break;
    case FIN_MENU:
        SelectObject(d->hDC, brush);
        for (int y = -1; y <= 1; y++) {
            int dy = y * dpi_scala(5, dpi);
            Ellipse(d->hDC, cx - dot, cy + dy - dot, cx + dot, cy + dy + dot);
        }
        break;
    }
    if ((d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT)) {
        InflateRect(&r, -dpi_scala(3, dpi), -dpi_scala(3, dpi));
        DrawFocusRect(d->hDC, &r);
    }
    RestoreDC(d->hDC, saved);
    DeleteObject(pen);
    DeleteObject(brush);
}

static void fin_disegna_bottone(const DRAWITEMSTRUCT *d)
{
    if (fin_vista && (d->CtlID == ID_BACK || d->CtlID == ID_HOME ||
        d->CtlID == ID_RECENTI || d->CtlID == ID_RUOTA || d->CtlID == FIN_MENU)) {
        fin_disegna_icona(d);
        return;
    }
    RECT r = d->rcItem;
    RECT testo = r;
    HBRUSH riempimento;
    HFONT font;
    COLORREF bordo;
    COLORREF colore_testo;
    char etichetta[64];
    int stato;
    int contesto;

    if (d->CtlType != ODT_BUTTON || !d->hwndItem) {
        return;
    }
    contesto = SaveDC(d->hDC);
    if (!contesto) {
        return;
    }
    stato = GetWindowTextA(d->hwndItem, etichetta, sizeof(etichetta));
    if (stato < 0) {
        etichetta[0] = '\0';
    }
    if (fin_contrasto_alto) {
        riempimento = CreateSolidBrush(GetSysColor(
            (d->itemState & ODS_SELECTED) ? COLOR_HIGHLIGHT : COLOR_BTNFACE));
        bordo = GetSysColor(COLOR_BTNTEXT);
        colore_testo = !IsWindowEnabled(d->hwndItem)
                     ? GetSysColor(COLOR_GRAYTEXT)
                     : GetSysColor((d->itemState & ODS_SELECTED)
                                   ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT);
    } else if (fin_tema_scuro) {
        riempimento = CreateSolidBrush((d->itemState & ODS_SELECTED)
                                      ? RGB(64, 64, 64) : RGB(46, 46, 46));
        bordo = RGB(78, 78, 78);
        colore_testo = IsWindowEnabled(d->hwndItem)
                     ? fin_colore_testo : RGB(145, 145, 145);
    } else {
        riempimento = CreateSolidBrush((d->itemState & ODS_SELECTED)
                                      ? GetSysColor(COLOR_3DSHADOW)
                                      : GetSysColor(COLOR_BTNFACE));
        bordo = GetSysColor(COLOR_BTNSHADOW);
        colore_testo = IsWindowEnabled(d->hwndItem)
                     ? GetSysColor(COLOR_BTNTEXT)
                     : GetSysColor(COLOR_GRAYTEXT);
    }
    if (!riempimento) {
        RestoreDC(d->hDC, contesto);
        return;
    }
    FillRect(d->hDC, &r, riempimento);
    DeleteObject(riempimento);
    {
        HPEN penna = CreatePen(PS_SOLID, 1, bordo);
        if (penna) {
            HGDIOBJ vecchia_penna = SelectObject(d->hDC, penna);
            HGDIOBJ vecchio_brush =
                SelectObject(d->hDC, GetStockObject(NULL_BRUSH));

            Rectangle(d->hDC, r.left, r.top, r.right, r.bottom);
            SelectObject(d->hDC, vecchia_penna);
            SelectObject(d->hDC, vecchio_brush);
            DeleteObject(penna);
        }
    }
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, colore_testo);
    font = (HFONT)SendMessageW(d->hwndItem, WM_GETFONT, 0, 0);
    if (!font) {
        font = fin_font_ui;
    }
    if (font) {
        SelectObject(d->hDC, font);
    }
    DrawTextA(d->hDC, etichetta, -1, &testo,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if ((d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT)) {
        InflateRect(&r, -4, -4);
        DrawFocusRect(d->hDC, &r);
    }
    RestoreDC(d->hDC, contesto);
}

static LRESULT CALLBACK fin_log_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SIZE && fin_log) {
        MoveWindow(fin_log, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
        return 0;
    }
    if (msg == WM_CTLCOLORSTATIC) {
        SetTextColor((HDC)wp, fin_colore_log);
        SetBkColor((HDC)wp, fin_colore_sfondo);
        return (LRESULT)fin_brush_sfondo;
    }
    if (msg == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (msg == WM_NCDESTROY) { fin_log_finestra = fin_log = NULL; }
    return DefWindowProcA(h, msg, wp, lp);
}

static void fin_apri_log(void)
{
    if (fin_log_finestra) { SetForegroundWindow(fin_log_finestra); return; }
    WNDCLASSA wc = {0};
    wc.lpfnWndProc = fin_log_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "HabumiActivityLog";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    if (!RegisterClassA(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { return; }
    UINT dpi = dpi_di_finestra(fin_hwnd);
    fin_log_finestra = CreateWindowExA(WS_EX_TOOLWINDOW, wc.lpszClassName,
        "Habumi - Activity log", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
        dpi_scala(640, dpi), dpi_scala(400, dpi), fin_hwnd, NULL, wc.hInstance, NULL);
    if (!fin_log_finestra) { return; }
    fin_log = CreateWindowA("EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL |
        ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0, 0, 0,
        fin_log_finestra, NULL, wc.hInstance, NULL);
    if (!fin_log) { DestroyWindow(fin_log_finestra); return; }
    SendMessageA(fin_log, EM_SETLIMITTEXT, FIN_LOG_TETTO, 0);
    SendMessageW(fin_log, WM_SETFONT, (WPARAM)fin_font_log, TRUE);
    RECT client;
    GetClientRect(fin_log_finestra, &client);
    MoveWindow(fin_log, 0, 0, client.right, client.bottom, TRUE);
    fin_aggiorna_tema();
    ShowWindow(fin_log_finestra, SW_SHOW);
    finestra_passo();
}

void finestra_avviso(const char *text,bool capturing)
{
    snprintf(fin_avviso,sizeof(fin_avviso),"%s",text?text:"");fin_catturando=capturing;
    if(fin_tooltips && fin_more){
        TOOLINFOA info={.cbSize=sizeof(info),.uFlags=TTF_IDISHWND,.hwnd=fin_hwnd,.uId=(UINT_PTR)fin_more,.lpszText=fin_avviso};
        SendMessageA(fin_tooltips,TTM_UPDATETIPTEXTA,0,(LPARAM)&info);
    }
}
static void fin_menu_mostra(void)
{
    HMENU menu = CreatePopupMenu();
    RECT r;
    if (!menu || !GetWindowRect(fin_more, &r)) { if (menu) DestroyMenu(menu); return; }
    AppendMenuA(menu, MF_STRING, FIN_ADATTA, "Fit window");
    AppendMenuA(menu, MF_STRING, FIN_FULLSCREEN, fin_fullscreen.active?"Exit full screen":"Full screen");
    AppendMenuA(menu, MF_STRING, ID_APPS, "Apps...");
    AppendMenuA(menu, MF_STRING, ID_EXPORT, "Export Android file...");
    AppendMenuA(menu, MF_STRING, ID_SETTINGS, "Settings...");
    AppendMenuA(menu, MF_STRING|(fin_catturando?MF_GRAYED:0), ID_SCREENSHOT, "Save screenshot");
    AppendMenuA(menu, MF_STRING, ID_OPEN_SHOTS, "Open screenshots folder");
    if(fin_avviso[0])AppendMenuA(menu,MF_STRING|MF_GRAYED,0,fin_avviso);
    AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
    const int actions[] = {ID_POWER, ID_VOL_SU, ID_VOL_GIU, ID_TASTI, ID_VARIANTE};
    const char *labels[] = {"Power", "Volume up", "Volume down", "Key mapping...", "Android variant..."};
    for (unsigned j = 0; j < sizeof(actions) / sizeof(actions[0]); j++) {
        bool enabled = false;
        for (unsigned i = 0; i < sizeof(fin_elenco) / sizeof(fin_elenco[0]); i++) {
            if (fin_elenco[i].id == actions[j]) { enabled = IsWindowEnabled(fin_bottoni[i]); }
        }
        AppendMenuA(menu, MF_STRING | (enabled ? 0 : MF_GRAYED), actions[j], labels[j]);
    }
    AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuA(menu, MF_STRING, ID_DATI, "Data management...");
    AppendMenuA(menu, MF_STRING, ID_UPDATES, "Updates...");
    AppendMenuA(menu, MF_STRING, FIN_LOG, "Activity log...");
    SetForegroundWindow(fin_hwnd);
    UINT selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN,
                                   r.right, r.top, 0, fin_hwnd, NULL);
    DestroyMenu(menu);
    PostMessageA(fin_hwnd, WM_NULL, 0, 0);
    if (selected == FIN_LOG) { fin_apri_log(); }
    else if (selected == FIN_ADATTA) { fin_adatta(true); }
    else if (selected == FIN_FULLSCREEN) { fullscreen_toggle(fin_hwnd,&fin_fullscreen); }
    else if (selected) { PostMessageA(fin_hwnd, WM_APP + 2, selected, (LPARAM)fin_more); }
}

static LRESULT CALLBACK fin_wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if(msg==WM_COPYDATA)return apps_receive((const COPYDATASTRUCT*)lp);
    switch (msg) {
    case WM_ACTIVATE:
        if (fin_vista && LOWORD(wp) == WA_INACTIVE) { sessione_focus(false); }
        break;
    case WM_SETFOCUS:
        if (fin_vista) { sessione_focus(true); }
        break;
    case WM_CLOSE:
        /* Closing the shell window IS closing the app: there are not two exit
         * paths with different meanings. main.c decides shutdown, knowing what
         * state we are in. */
        PostMessageA(h, WM_APP + 1, 0, 0);
        return 0;

    case WM_DESTROY:
        /* Unregister BEFORE disappearing: Windows cleans it up when the window
         * dies anyway, but doing it here makes visible that registration
         * existed. If never registered, the call fails and does nothing. */
        RemoveClipboardFormatListener(h);
        PostQuitMessage(0);
        return 0;

    case WM_NCDESTROY:
        if (fin_font_ui) {
            DeleteObject(fin_font_ui);
            fin_font_ui = NULL;
        }
        if (fin_font_titolo) {
            DeleteObject(fin_font_titolo);
            fin_font_titolo = NULL;
        }
        if (fin_font_log) {
            DeleteObject(fin_font_log);
            fin_font_log = NULL;
        }
        if (fin_brush_sfondo) {
            DeleteObject(fin_brush_sfondo);
            fin_brush_sfondo = NULL;
        }
        if (fin_dwm_modulo) {
            FreeLibrary(fin_dwm_modulo);
            fin_dwm_modulo = NULL;
        }
        fin_hwnd = NULL;
        return DefWindowProcA(h, msg, wp, lp);

    case WM_CLIPBOARDUPDATE:
        /* Windows clipboard changed. Do NOTHING slow here, as in every other
         * branch of this wndproc: reading, converting, and handing off to the
         * server costs time, and this fires on EVERY copy by anyone, not just
         * ours. Forward to main.c just like buttons with WM_APP+2 -- and for
         * the same added reason: window.c must not know the clipboard channel,
         * or it becomes the file that knows everything again. */
        PostMessageA(h, GUSCIO_MSG_APPUNTI_HOST, 0, 0);
        return 0;

    case WM_SIZE:
        fin_disponi(LOWORD(lp), HIWORD(lp), dpi_di_finestra(h));
        return 0;

    case WM_GETMINMAXINFO: {
        if(fin_fullscreen.active)return 0;
        MINMAXINFO *misure = (MINMAXINFO *)lp;
        UINT dpi = dpi_di_finestra(h);
        if (fin_vista) {
            MONITORINFO monitor = {.cbSize = sizeof(monitor)};
            int bx, by, rail = dpi_scala(FIN_BARRA, dpi);
            fin_bordi(dpi, &bx, &by);
            int gh = dpi_scala(200, dpi);
            int gw = (int)((int64_t)gh * fin_guest_w / fin_guest_h);
            if (gw < dpi_scala(160, dpi)) {
                gw = dpi_scala(160, dpi);
                gh = (int)(((int64_t)gw * fin_guest_h + fin_guest_w - 1) / fin_guest_w);
            }
            misure->ptMinTrackSize.x = gw + rail + bx;
            misure->ptMinTrackSize.y = gh + by;
            if (GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &monitor)) {
                CompatSize fit = compat_fit(fin_guest_w, fin_guest_h,
                    monitor.rcWork.right - monitor.rcWork.left - bx,
                    monitor.rcWork.bottom - monitor.rcWork.top - by, rail);
                misure->ptMaxSize.x = fit.width + bx;
                misure->ptMaxSize.y = fit.height + by;
                misure->ptMaxPosition.x = monitor.rcWork.left - monitor.rcMonitor.left;
                misure->ptMaxPosition.y = monitor.rcWork.top - monitor.rcMonitor.top;
            }
            return 0;
        }

        /* Enough client area for at least four buttons per row and a readable
         * log; grows together with controls on DPI change. */
        misure->ptMinTrackSize.x = dpi_scala(420, dpi);
        misure->ptMinTrackSize.y = dpi_scala(300, dpi);
        return 0;
    }

    case WM_SIZING: {
        if (!fin_vista) { break; }
        RECT *r = (RECT *)lp;
        MONITORINFO monitor = {.cbSize = sizeof(monitor)};
        if (!GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &monitor)) { break; }
        UINT dpi = dpi_di_finestra(h);
        int bx, by;
        fin_bordi(dpi, &bx, &by);
        bool horizontal = wp == WMSZ_LEFT || wp == WMSZ_RIGHT;
        CompatSize fit = compat_fit(fin_guest_w, fin_guest_h,
            horizontal ? r->right - r->left - bx : monitor.rcWork.right - monitor.rcWork.left - bx,
            horizontal ? monitor.rcWork.bottom - monitor.rcWork.top - by : r->bottom - r->top - by,
            dpi_scala(FIN_BARRA, dpi));
        if (!fit.width || !fit.height) { break; }
        if (wp == WMSZ_LEFT || wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) {
            r->left = r->right - fit.width - bx;
        } else { r->right = r->left + fit.width + bx; }
        if (wp == WMSZ_TOP || wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) {
            r->top = r->bottom - fit.height - by;
        } else { r->bottom = r->top + fit.height + by; }
        return TRUE;
    }

    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        fin_aggiorna_tema();
        return DefWindowProcA(h, msg, wp, lp);

    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;

        SetTextColor(dc, (HWND)lp == fin_log
                         ? fin_colore_log : fin_colore_testo);
        SetBkColor(dc, fin_colore_sfondo);
        return (LRESULT)fin_brush_sfondo;
    }

    case WM_ERASEBKGND: {
        RECT cliente;

        GetClientRect(h, &cliente);
        FillRect((HDC)wp, &cliente, fin_brush_sfondo);
        return 1;
    }

    case WM_DRAWITEM:
        fin_disegna_bottone((const DRAWITEMSTRUCT *)lp);
        return TRUE;

    case WM_DROPFILES:
        fin_rilascio((HDROP)wp);
        /* DragFinish frees the memory Windows allocated for the drop: without
         * it, every drag-and-drop leaks. Lives here rather than inside
         * fin_rilascio because the handle belongs to the message, not the
         * function reading it. */
        DragFinish((HDROP)wp);
        return 0;

    case WM_DISPLAYCHANGE:
        if(fin_fullscreen.active)fullscreen_monitor(h,&fin_fullscreen);
        return 0;
    case WM_DPICHANGED: {
        if(fin_fullscreen.active){
            RECT cliente;
            fullscreen_monitor(h,&fin_fullscreen);
            GetClientRect(h,&cliente);
            fin_disponi(cliente.right,cliente.bottom,HIWORD(wp));
            return 0;
        }
        /* THE WINDOW MOVED TO A MONITOR WITH A DIFFERENT SCALE.
         *
         * lParam carries Windows' SUGGESTED rect: apply it instead of
         * computing our own, because it alone accounts for the relative
         * position of both monitors -- a window straddling two displays has no
         * "right" position derivable from scale alone.
         *
         * wParam carries the new DPI (same in both WORDs, one per axis); use
         * it instead of calling GetDpiForWindow again: during this message it
         * is the authoritative source.
         *
         * Still call fin_disponi after SetWindowPos instead of relying on
         * WM_SIZE: if the suggested rect has the same size as before (two
         * monitors of different scales can produce that), SetWindowPos sends
         * no WM_SIZE and layout would stay at the old DPI. fin_disponi is
         * idempotent, so the extra call in the normal case just costs two
         * rounds of MoveWindow.
         *
         * DECLARED LIMITATION: this branch has NOT been verified on a real
         * two-monitor move -- this machine has only one screen. See
         * app/SHELL.md. */
        const RECT *r = (const RECT *)lp;
        RECT cliente;

        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left,
                     r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        GetClientRect(h, &cliente);
        fin_disponi(cliente.right, cliente.bottom, LOWORD(wp));
        if (fin_vista && !IsZoomed(h)) { fin_adatta(false); }
        registro_riga(REG_GUSCIO, "DPI changed to %u: geometry %ldx%ld "
                      "applied and layout redone",
                      (unsigned)LOWORD(wp), r->right - r->left,
                      r->bottom - r->top);
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wp) == FIN_MENU) { fin_menu_mostra(); return 0; }
        /* Forward to main.c instead of pressing keys here: window.c must not
         * know adb, or it becomes the file that knows everything.
         *
         * FORWARDED because WM_COMMAND goes to wndproc, not the queue
         * GetMessage reads: an "if (msg.message == WM_COMMAND)" block in the
         * message loop would never fire. The bug would be silent -- buttons
         * that click and do nothing. */
        PostMessageA(h, WM_APP + 2, wp, lp);
        return 0;

    case WM_TIMER:
        /* Handled by main.c's message loop, which knows VM state. Consume
         * here so it does not fall into DefWindowProc. */
        return 0;

    case WM_QUERYENDSESSION:
        /* The ONLY moment Windows grants time before killing everything.
         * Request shutdown and return TRUE: refusing would block PC shutdown,
         * which nobody wants for an emulator. Granted time is a few seconds --
         * MEASURED clean shutdown (Task 6, closing the Android window) takes
         * 4485 ms, so it barely fits and not always: it depends on how long
         * Windows gives that day, unknowable ahead of time. */
        PostMessageA(h, WM_APP + 1, 0, 0);
        return TRUE;

    case WM_ENDSESSION:
        if (wp) {
            /* Windows is shutting down NOW: no time left to wait for clean
             * shutdown, do what we can and exit. */
            registro_riga(REG_GUSCIO, "Windows is shutting down");
        }
        return 0;

    /* SHELL MESSAGES ARE DELIVERED HERE, not from main()'s loop. See
     * finestra_messaggi_guscio in shell.h for the full reason: in short, every
     * modal (MessageBoxA, TrackPopupMenu) pumps with its OWN loop ignorant of
     * that check and lets them fall into DefWindowProcA -- including WM_APP+1
     * from WM_QUERYENDSESSION, i.e., clean VM shutdown during Windows
     * shutdown.
     *
     * Bare numbers stay for the two originating in this file (posted by
     * WM_CLOSE/WM_QUERYENDSESSION and WM_COMMAND); the other three have names
     * because they arrive from elsewhere. */
    case WM_APP + 1:                  /* close requested */
    case WM_APP + 2:                  /* button pressed */
    case GUSCIO_MSG_APPUNTI_HOST:
    case GUSCIO_MSG_APPUNTI_GUEST:
    case GUSCIO_MSG_VARIANTE_PRONTA:
        if (fin_msg_guscio) {
            fin_msg_guscio(msg, wp, lp);
        }
        return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

static LRESULT CALLBACK fin_vista_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KILLFOCUS && !IsChild(h, (HWND)wp)) {
        sessione_focus(false);
    }
    if (msg == WM_SETFOCUS || msg == WM_LBUTTONDOWN) {
        sessione_focus(true);
        return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

bool finestra_apri(const Config *c)
{
    WNDCLASSA wc = {0};
    size_t i;

    /* Config is genuinely needed: dropping an APK needs the adb port to
     * install it. */
    fin_config = c;
    fin_guest_w = c->larghezza;
    fin_guest_h = c->altezza;
    fin_ora_avvio = (DWORD)GetTickCount64();
    fin_aggiorna_tema();
    wc.lpfnWndProc = fin_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = FIN_CLASSE;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    if (!RegisterClassA(&wc)) {
        return false;
    }

    fin_hwnd = CreateWindowA(FIN_CLASSE, "Habumi",
                             WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                             FIN_LARGHEZZA, FIN_ALTEZZA, NULL, NULL,
                             wc.hInstance, NULL);
    if (!fin_hwnd) {
        return false;
    }
    fin_aggiorna_tema();

    const char *single = getenv("HABUMI_SINGLE_WINDOW");
    if (single && !strcmp(single, "1")) {
        WNDCLASSA view = {0};
        view.lpfnWndProc = fin_vista_proc;
        view.hInstance = wc.hInstance;
        view.lpszClassName = "HabumiA1View";
        view.hCursor = LoadCursor(NULL, IDC_ARROW);
        view.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        if (!RegisterClassA(&view)) { return false; }
        fin_vista = CreateWindowA(view.lpszClassName, "Android view",
            WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP,
            0, 0, 1, 1, fin_hwnd, NULL, wc.hInstance, NULL);
        if (!fin_vista || !sessione_avvia(fin_vista)) {
            registro_riga(REG_GUSCIO, "session: cannot prepare the A1 child window");
            return false;
        }
        SetWindowTextA(fin_hwnd, "Habumi - Starting Android");
    } else {
        SetEnvironmentVariableA("HABUMI_SESSION", NULL);
        SetEnvironmentVariableA("HABUMI_PARENT", NULL);
        SetEnvironmentVariableA("HABUMI_OWNER", NULL);
    }

    /* From here on the window accepts dropped files. Must be called on the
     * MAIN window: child controls do not inherit acceptance, rightly so --
     * dropping applies to the whole window, not the panel. */
    DragAcceptFiles(fin_hwnd, TRUE);

    /* And from here on the window gets WM_CLIPBOARDUPDATE on every Windows
     * clipboard change, whoever copied.
     *
     * AddClipboardFormatListener rather than the old SetClipboardViewer chain:
     * that chains windows together and a single dying observer breaks it for
     * everyone downstream -- a bug that would not be ours yet look like ours.
     *
     * If it fails, LOG IT: without this line the symptom is "I copy and
     * nothing reaches the guest", identical to a disconnected guest, and
     * nobody would know which side to check. Not a reason to abort opening the
     * window: guest -> Windows still works. */
    if (!AddClipboardFormatListener(fin_hwnd)) {
        registro_riga(REG_GUSCIO, "clipboard: the window could not start "
                      "listening for Windows clipboard changes "
                      "(%lu): what you copy here will not reach Android, "
                      "the other direction still works", GetLastError());
    }

    /* Controls are created at ZERO geometry and sized by fin_disponi below.
     * Not laziness: at CreateWindowA time the window DPI is not yet known, and
     * writing coordinates here would duplicate position constants -- the exact
     * duplication that already made panel width diverge (FIN_LARGHEZZA - 40 at
     * creation, w - 20 in WM_SIZE). */
    if (!fin_vista) {
    fin_titolo = CreateWindowA("STATIC", "Android runtime",
                             WS_CHILD | WS_VISIBLE | SS_LEFT,
                             0, 0, 0, 0, fin_hwnd, NULL, wc.hInstance, NULL);
    /* Title and current phase share a compact header. */
    fin_fasi = CreateWindowA("STATIC", "Starting...",
                             WS_CHILD | WS_VISIBLE, 0, 0, 0, 0,
                             fin_hwnd, NULL, wc.hInstance, NULL);

    }

    for (i = 0; i < sizeof(fin_elenco) / sizeof(fin_elenco[0]); i++) {
        fin_bottoni[i] = CreateWindowA("BUTTON", fin_elenco[i].etichetta,
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                       BS_OWNERDRAW,
                                       0, 0, 0, 0, fin_hwnd,
                                       (HMENU)(INT_PTR)fin_elenco[i].id,
                                       wc.hInstance, NULL);
    }
    finestra_bottoni(false);

    if (fin_vista) {
        fin_more = CreateWindowA("BUTTON", "More", WS_CHILD | WS_VISIBLE |
            WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, fin_hwnd,
            (HMENU)(INT_PTR)FIN_MENU, wc.hInstance, NULL);
        if (!fin_more) { return false; }
        INITCOMMONCONTROLSEX common = {sizeof(common), ICC_WIN95_CLASSES};
        InitCommonControlsEx(&common);
        fin_tooltips = CreateWindowExA(WS_EX_TOPMOST, TOOLTIPS_CLASSA, NULL,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
            CW_USEDEFAULT, CW_USEDEFAULT, fin_hwnd, NULL, wc.hInstance, NULL);
        if (fin_tooltips) {
            for (i = 0; i <= sizeof(fin_bottoni) / sizeof(fin_bottoni[0]); i++) {
                TOOLINFOA info = {0};
                info.cbSize = sizeof(info);
                info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                info.hwnd = fin_hwnd;
                info.uId = (UINT_PTR)(i == 9 ? fin_more : fin_bottoni[i]);
                info.lpszText = (char *)(i == 9 ? "More" : fin_elenco[i].etichetta);
                SendMessageA(fin_tooltips, TTM_ADDTOOLA, 0, (LPARAM)&info);
            }
        }
    } else {

    fin_log_label = CreateWindowA("STATIC", "Activity log",
                             WS_CHILD | WS_VISIBLE | SS_LEFT,
                             0, 0, 0, 0, fin_hwnd, NULL, wc.hInstance, NULL);

    fin_log = CreateWindowA("EDIT", "",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                            WS_BORDER |
                            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                            0, 0, 0, 0,
                            fin_hwnd, NULL, wc.hInstance, NULL);
    /* Raise IMMEDIATELY before the first serial line arrives: an EDIT's
     * default 30000-char limit fills within seconds of boot (see the note on
     * FIN_LOG_TETTO/FIN_LOG_TRONCA above for the measurement). Use
     * FIN_LOG_TETTO and not FIN_LOG_TRONCA on purpose: the control cap must
     * stay ABOVE the application truncation threshold, never equal, or
     * truncation becomes unreachable (see the comment above the macro). */
    SendMessageA(fin_log, EM_SETLIMITTEXT, FIN_LOG_TETTO, 0);
    }

    /* CREATE AT REFERENCE SIZE, THEN SCALE. At CreateWindowA time no HWND
     * exists yet to query DPI, so 760x520 are reference pixels: on this
     * machine at 200% that would be HALF the window needed. Scale as soon as
     * the handle exists.
     *
     * Then lay out EXPLICITLY instead of relying on WM_SIZE from
     * SetWindowPos: at 96 DPI the size does not change, no WM_SIZE arrives,
     * and controls stay at zero geometry -- a blank window on every unscaled
     * monitor. The easiest bug to introduce here, and the most visible.
     */
    {
        UINT dpi = dpi_di_finestra(fin_hwnd);
        RECT cliente;

        if (fin_vista) { fin_adatta(true); }
        else { SetWindowPos(fin_hwnd, NULL, 0, 0, dpi_scala(FIN_LARGHEZZA, dpi),
                     dpi_scala(FIN_ALTEZZA, dpi),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }
        GetClientRect(fin_hwnd, &cliente);
        fin_disponi(cliente.right, cliente.bottom, dpi);
    }

    SetTimer(fin_hwnd, FIN_TIMER, 500, NULL);
    ShowWindow(fin_hwnd, SW_SHOW);
    return true;
}
