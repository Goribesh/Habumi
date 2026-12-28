/*
 * Habumi -- run Android apps natively on Windows on ARM
 * Copyright (C) 2026 Godziller
 *
 * Free software under the GNU General Public License version 2. The full
 * text is in the LICENSE file at the root of this repository.
 */

/* winq-input.c
 * Touch: translates Windows WM_POINTER* messages into the events Android
 * expects from a touchscreen.
 *
 * The measurement motivating this file: with the SDL backend the guest
 * received 864 ABS_X and 952 ABS_Y but ZERO BTN_TOUCH out of 1058 EV_KEY
 * events, and Android discards motion from an absolute device that does not
 * report contact. The pointer did not move.
 *
 * The bug was NOT in QEMU: hw/input/virtio-input-hid.c:34 already maps
 * [INPUT_BUTTON_TOUCH] = BTN_TOUCH, and virtio_multitouch_init (lines 498-523)
 * declares ABS_MT_SLOT / ABS_MT_TRACKING_ID / ABS_MT_POSITION_X / _Y plus
 * INPUT_PROP_DIRECT. It was SDL that never called the touch path.
 * All it takes is calling it, and console_handle_touch_event
 * (ui/console.c:600-663) does it in a single call -- the path ui/gtk.c:1204
 * has used for years.
 *
 * WATCH OUT for the command line: the events produced here need a handler with
 * INPUT_EVENT_MASK_MTT, and the only one that has it is
 * virtio_multitouch_handler (hw/input/virtio-input-hid.c:449-454). Without
 * "-device virtio-multitouch-pci", qemu_input_find_handler (ui/input.c:101-122)
 * finds nobody for MTT events and silently drops them, while BTN_TOUCH would
 * land on another device: no error, no touch.
 *
 * There is ALSO a "-device virtio-mouse-pci", for the wheel, and it also
 * claims BTN. It does not steal touch for a specific reason: the command line
 * binds keyboard and multitouch to the console with display=gpu0 and leaves
 * the mouse unbound, so qemu_input_find_handler delivers what arrives with
 * winq.con to multitouch and what arrives with NULL to the mouse. The full
 * detail is in the comment on winq_rotella at the bottom of this file. If
 * someone removed those display=gpu0 options from the command line, touch
 * would die: that is the only way this addition can cause harm, and it is
 * immediately obvious.
 *
 * No GL here, on purpose: this file knows nothing about presentation, and the
 * only thing it shares with winq-present.c is geometry -- the same WinqGeom,
 * hence the same formula, so drawing and touch cannot diverge (see the comment
 * in winq-coord.h).
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "ui/console.h"
#include "ui/input.h"
#include "winq.h"
#include "winq-wheel.h"

/* Per-finger state, one for the lifetime of the process, like touch_slots in
 * ui/gtk.c:135. It is not "ours": console_handle_touch_event writes it, and it
 * is the single authoritative copy of which fingers are down. The compensation
 * below queries it instead of keeping its own counter, precisely so the two
 * cannot diverge. */
static struct touch_slot winq_touch_slots[INPUT_EVENT_SLOTS_MAX];

/* The IDs Windows assigns to pointers are non-contiguous and do not restart
 * from zero, whereas slots must be: console_handle_touch_event uses the passed
 * number as an INDEX into the array above and rejects anything >=
 * INPUT_EVENT_SLOTS_MAX.
 *
 * "in_uso" is separate from the ID, and zero is not used as a free-slot
 * sentinel: Windows does not document 0 as an impossible ID, and if it ever
 * assigned it the slot would look free while a finger sits on it. The symptom
 * would be a finger that never releases. */
typedef struct {
    UINT32 id;
    bool in_uso;
} WinqDito;
static WinqDito winq_dita[INPUT_EVENT_SLOTS_MAX];

/* We emitted BTN_TOUCH=1 and have not yet emitted the matching 0: see the
 * compensation at the bottom of winq_handle_pointer_event. */
static bool winq_btn_touch_giu;

/* Optional touch diagnostics, off if the env var is unset. Used to verify
 * spatial correspondence: getevent inside the guest shows ARRIVING
 * coordinates, not window starting coordinates, and without both halves you
 * cannot tell whether an offset comes from mapping or from Android.
 *
 * Named NOT WINQ_DIAG: that one is already taken by the winq-emu bridge
 * diagnostics (guest/README.md:108) and reusing it would mix two logs. */
bool winq_diag_tocco(void)
{
    static int stato = -1;

    if (stato < 0) {
        const char *v = getenv("WINQ_DIAG_TOCCO");
        stato = (v && *v && *v != '0') ? 1 : 0;
    }
    return stato == 1;
}

/* MANDATORY, not a formality: for slots, zero is not the idle state.
 * console_handle_touch_event (ui/console.c:628-639) iterates over ALL slots on
 * every event and skips only those with tracking_id == -1. With the array
 * merely zeroed by the loader every slot has tracking_id 0, which to that
 * function means "active finger, id 0": on the first touch it would emit
 * position and BTN_TOUCH for all ten fingers, all at (0,0). Symptom: ten
 * ghost touches in the corner of the guest screen on every event, with the
 * real touch lost in the middle.
 *
 * ui/gtk.c:2353-2356 runs this exact loop for this exact reason. The code
 * originally planned for this task did not have it. */
void winq_input_init(void)
{
    int i;

    for (i = 0; i < INPUT_EVENT_SLOTS_MAX; i++) {
        winq_touch_slots[i].tracking_id = -1;
        winq_dita[i].in_uso = false;
    }
    winq_btn_touch_giu = false;
}

uint64_t winq_slot_per_pointer(UINT32 pointer_id, InputMultiTouchType type)
{
    int i;

    for (i = 0; i < INPUT_EVENT_SLOTS_MAX; i++) {
        if (winq_dita[i].in_uso && winq_dita[i].id == pointer_id) {
            if (type == INPUT_MULTI_TOUCH_TYPE_END) {
                winq_dita[i].in_uso = false;
            }
            return i;
        }
    }

    if (type != INPUT_MULTI_TOUCH_TYPE_BEGIN) {
        /* Update or release of a finger we never saw go down: happens if the
         * window opens with a finger already resting, or after a
         * WM_POINTERCAPTURECHANGED that already closed the touch. Caller drops. */
        return INPUT_EVENT_SLOTS_MAX;
    }

    for (i = 0; i < INPUT_EVENT_SLOTS_MAX; i++) {
        if (!winq_dita[i].in_uso) {
            winq_dita[i].id = pointer_id;
            winq_dita[i].in_uso = true;
            return i;
        }
    }
    /* More fingers than the guest device declares: ignore the eleventh rather
     * than stealing a slot from one of the ten already down. */
    return INPUT_EVENT_SLOTS_MAX;
}

void winq_handle_pointer_event(uint64_t slot, int wx, int wy,
                               InputMultiTouchType type)
{
    Error *err = NULL;
    bool qualcuno_giu = false;
    int gx = 0, gy = 0;
    int i;

    if (slot >= INPUT_EVENT_SLOTS_MAX) {
        return;
    }

    if (type == INPUT_MULTI_TOUCH_TYPE_END) {
        /* On release the position carries no information: the END branch of
         * console_handle_touch_event only emits tracking_id = -1. However,
         * that function writes slot->x/y BEFORE inspecting type
         * (ui/console.c:621-623), so passing (0,0) would leave a never-touched
         * coordinate in the slot. Pass back the last known position. */
        gx = winq_touch_slots[slot].x;
        gy = winq_touch_slots[slot].y;
    } else if (!winq_win_to_guest(&winq.geom, wx, wy, &gx, &gy)) {
        /* A touch in the black bars is DROPPED, not clamped to the edge:
         * clamping would produce ghost touches on the side of the screen,
         * which in Android's UI open side panels the user never asked for.
         *
         * If a finger that is already down drags outside the image, its
         * updates land here and the finger stays where it was: it does not
         * lift on its own, because the real finger is still on the glass. It
         * will lift on its WM_POINTERUP, which takes the END branch above
         * rather than this one. */
        if (winq_diag_tocco()) {
            info_report("winq touch: (%d,%d) outside the image, dropped "
                        "(window %dx%d, guest %dx%d)", wx, wy,
                        winq.geom.win_w, winq.geom.win_h,
                        winq.geom.guest_w, winq.geom.guest_h);
        }
        return;
    }

    /* A FINGER BORN IN THE BLACK BARS IS NOT LOST FOREVER.
     *
     * Caught in final review: the branch above alone was not enough.
     * console_handle_touch_event assigns tracking_id ONLY on BEGIN
     * (ui/console.c:624-626). Once BEGIN was dropped because it fell outside
     * the image, the slot stayed bound to pointer_id with tracking_id -1, and
     * EVERY subsequent update was skipped by that function even after the
     * finger dragged into the image.
     *
     * Symptom: a swipe starting from the edge does absolutely nothing,
     * silently and with no error. On a window with wide black bars -- i.e.
     * whenever aspect ratios do not match -- that is a normal gesture, not an
     * edge case.
     *
     * The fix is not clamping to the edge: the reason written above still
     * holds, a clamped touch would open Android side panels on its own.
     * Instead, PROMOTE the first update that makes it inside: to Android that
     * finger starts where it crossed the image edge, which is exactly what
     * the user sees.
     *
     * The condition checks tracking_id rather than our own counter, for the
     * same reason as the BTN_TOUCH compensation below: the slot array is the
     * single authoritative source, and it is what the upstream function reads. */
    if (type == INPUT_MULTI_TOUCH_TYPE_UPDATE &&
        winq_touch_slots[slot].tracking_id == -1) {
        if (winq_diag_tocco()) {
            info_report("winq touch: slot %d enters the image after a dropped "
                        "BEGIN, promoted to BEGIN", (int)slot);
        }
        type = INPUT_MULTI_TOUCH_TYPE_BEGIN;
    }

    if (winq_diag_tocco()) {
        info_report("winq touch: slot %d type %d window (%d,%d) -> guest "
                    "(%d,%d) [window %dx%d, guest %dx%d]",
                    (int)slot, (int)type, wx, wy, gx, gy,
                    winq.geom.win_w, winq.geom.win_h,
                    winq.geom.guest_w, winq.geom.guest_h);
    }

    console_handle_touch_event(winq.con, winq_touch_slots, slot,
                               winq.geom.guest_w, winq.geom.guest_h,
                               gx, gy, type, &err);
    if (err) {
        /* Cannot trigger: the function's only error_setg is on
         * num_slot >= INPUT_EVENT_SLOTS_MAX, already excluded above. Still
         * reported, because swallowing it would silence a future upstream
         * change in that function. */
        error_report_err(err);
        return;
    }

    /* BTN_TOUCH RELEASE COMPENSATION.
     *
     * Measured by reading ui/console.c:637-658: console_handle_touch_event
     * emits qemu_input_queue_btn(INPUT_BUTTON_TOUCH, true) on EVERY update of
     * an active finger, but the END branch only emits tracking_id = -1 and
     * never sets the button back to false. In the Linux type-B multitouch
     * protocol, BTN_TOUCH must drop when the last finger lifts.
     *
     * Expected symptom without compensation: the first touch works, and then
     * Android thinks the finger stayed down forever -- a never-ending drag. No
     * error, no message: among the hardest bugs to diagnose, which is why this
     * task's verification counts the TWO transitions separately instead of
     * counting BTN_TOUCH occurrences.
     *
     * ui/gtk.c uses the same path and therefore has the same asymmetry: it is
     * upstream in QEMU, not an oversight here.
     *
     * The condition is not "type == END" but "no slot still has a valid
     * tracking_id", read from the array console_handle_touch_event itself
     * maintains. That way:
     *  - with multiple fingers, lifting the first does not clear contact
     *    while the others are still down;
     *  - there is no counter of our own that can diverge from QEMU's (for
     *    instance when a BEGIN was dropped in the black bars and its END
     *    arrives anyway);
     *  - a release is never emitted without a preceding press. */
    for (i = 0; i < INPUT_EVENT_SLOTS_MAX; i++) {
        if (winq_touch_slots[i].tracking_id != -1) {
            qualcuno_giu = true;
            break;
        }
    }

    if (qualcuno_giu) {
        /* At least one active finger: the call above just emitted BTN_TOUCH=1,
         * and sooner or later we will owe the 0. */
        winq_btn_touch_giu = true;
    } else if (winq_btn_touch_giu) {
        winq_btn_touch_giu = false;
        qemu_input_queue_btn(winq.con, INPUT_BUTTON_TOUCH, false);
        qemu_input_event_sync();
        if (winq_diag_tocco()) {
            info_report("winq touch: last finger up, BTN_TOUCH to 0 "
                        "(compensating for the asymmetry in "
                        "console_handle_touch_event)");
        }
    }
}

/* --- Keyboard -----------------------------------------------------------
 *
 * Much shorter than touch: no slots, no compensation, no state surviving a
 * single press. A key arrives, gets translated, gets sent.
 *
 * WATCH OUT FOR THE TABLE: use atset1, NOT win32. In keycodemapdb "win32"
 * means VIRTUAL-KEY codes (VK_*), not scan codes; AT set-1 scan codes live in
 * atset1. The plan said win32 and was wrong.
 *
 * MEASURED by the user on the physical keyboard: pressing M produced 2. That
 * is not coincidence, it is arithmetic -- M's scan code is 0x32, and 0x32 is
 * VK_2:
 *
 *     build/ui/input-keymap-win32-to-qcode.c.inc
 *       [0x32] = Q_KEY_CODE_2    // win32:50 (VK_2)
 *       [0x4d] = Q_KEY_CODE_M    // win32:77 (VK_M)
 *     build/ui/input-keymap-atset1-to-qcode.c.inc
 *       [0x32] = Q_KEY_CODE_M    // atset1:50
 *
 * Indexing the VK table with a scan code therefore yields a plausible wrong
 * key, which is the worst way to be wrong: no error, no dead key, just letters
 * that do not match.
 *
 * The wrapper is modeled on qemu_input_linux_to_qcode
 * (ui/input-keymap.c:25-31), the only sibling function with the same
 * table+length+bounds-check shape. */
static int winq_scancode_to_qcode(int scancode)
{
    if (scancode < 0 || (guint)scancode >= qemu_input_map_atset1_to_qcode_len) {
        /* Out of bounds means "key QEMU does not know", not a bug here. The
         * atset1 table has 57470 entries because it also indexes extended
         * 0xe0XX codes sparsely: most indices are zero, i.e.
         * Q_KEY_CODE_UNMAPPED. */
        return Q_KEY_CODE_UNMAPPED;
    }
    return qemu_input_map_atset1_to_qcode[scancode];
}

/* Single entry point per keyboard event. Called by winq-window.c for
 * WM_KEYDOWN/WM_KEYUP and their twins WM_SYSKEYDOWN/WM_SYSKEYUP (the latter
 * arrive when Alt is already down, e.g. Alt+Tab or Alt+F4: without catching
 * them too, pressing another key while holding Alt would never reach the
 * guest).
 *
 * vk (the virtual-key code, wParam) is received but DELIBERATELY ignored: it
 * depends on the active host keyboard layout. Under an Italian, French, or
 * German layout the same physical key produces different wParam values than on
 * a US layout, so using it would send the wrong key to the guest. The scan
 * code, by contrast, is POSITIONAL -- the same physical row/column always
 * yields the same scan code regardless of layout -- which is why QEMU's table
 * is indexed by scan code rather than virtual-key code. */
#include "winq-keycode.h"
void winq_key(WPARAM vk, LPARAM info, bool premuto)
{
    int scancode = winq_key_scancode(vk, info);
    int qcode;
    static bool synthetic_reported;

    if (!((info >> 16) & 0xff) && scancode && !synthetic_reported) {
        synthetic_reported = true;
        info_report("winq: synthetic keyboard input omitted its scan code; using the host key mapping");
    }

    /* Bit 24 of lParam distinguishes EXTENDED keys. Windows assigns the SAME
     * 7-bit scan code to pairs such as arrows and numpad 2/4/6/8/7/9/1/3, or
     * Delete and numpad dot: only this bit separates them.
     *
     * The prefix is 0xe000, NOT bit 0x80. Verified in the generated table:
     * atset1 encodes extended keys as 0xe0 followed by the scan code, and
     * there are ZERO entries between 0x80 and 0xff --
     *     [0xe048] = Q_KEY_CODE_UP        (up arrow)
     *     [0xe053] = Q_KEY_CODE_DELETE    (Delete)
     *     [0xe01c] = Q_KEY_CODE_KP_ENTER  (numpad Enter)
     * so with 0x80 every extended key landed on an empty entry and was dropped
     * silently: arrows never reached the guest at all.
     *
     * Ignoring the bit altogether would instead send the numpad key rather
     * than the arrow -- silently, with no error. */
    if (info & (1 << 24)) {
        scancode |= 0xe000;
    }

    qcode = winq_scancode_to_qcode(scancode);
    if (qcode == Q_KEY_CODE_UNMAPPED) {
        return;
    }

    /* No explicit qemu_input_event_sync() here, unlike touch just above:
     * qemu_input_event_send_key_qcode calls qemu_input_event_send_key
     * (ui/input.c), which already syncs on its own when the deferred key queue
     * (kbd_queue) is empty -- the normal case, since winq never goes through
     * that queue. Adding a second one here would break nothing but would be
     * redundant and misleading to readers, as if it were needed. */
    qemu_input_event_send_key_qcode(winq.con, qcode, premuto);
}

/* --- Wheel --------------------------------------------------------------
 *
 * WHY THE SENDER IS NULL, rather than winq.con as for touch. This is the key
 * to the whole mechanism, so it is explained here and nowhere else.
 *
 * In QEMU the wheel is not its own event type: it is a BUTTON
 * (INPUT_BUTTON_WHEEL_UP/DOWN), and hw/input/virtio-input-hid.c:111-117
 * translates it into EV_REL/REL_WHEEL for whichever virtio-input device
 * receives it. qemu_input_find_handler (ui/input.c:101) decides who receives
 * it: first pass over handlers bound to the sender's console, second pass over
 * unbound handlers, and the FIRST whose mask contains the event type wins.
 * Both virtio_mouse_handler (BTN|REL) and virtio_multitouch_handler (BTN|MTT)
 * claim BTN.
 *
 * The command line (app/shell/vm.c) binds keyboard and multitouch to the
 * console with display=gpu0 and leaves the mouse UNBOUND. Therefore:
 *   - touch, sent with winq.con, is picked up on the first pass by multitouch;
 *   - wheel, sent with NULL, skips the entire first pass (with con == NULL the
 *     skip condition is always true) and on the second pass finds the only
 *     unbound handler: the mouse.
 * Passing winq.con here would send the wheel to multitouch, which does not
 * declare EV_REL: no error, no scrolling. The failure would be SILENT.
 *
 * Both press and release are sent, as gtk and sdl do, even knowing that
 * virtio-input-hid.c:113 only translates the press (&& btn->down): the release
 * produces nothing and does no harm, and sending it keeps this code aligned
 * with the rest of QEMU instead of being a special case to explain. */
void winq_rotella(int delta)
{
    /* One mouse, one accumulator: static is fine and no extra state is needed. */
    static int resto;
    int scatti = winq_rotella_scatti(delta, &resto);
    InputButton pulsante;
    int i;

    if (scatti == 0) {
        return;
    }
    pulsante = scatti > 0 ? INPUT_BUTTON_WHEEL_UP : INPUT_BUTTON_WHEEL_DOWN;
    if (scatti < 0) {
        scatti = -scatti;
    }
    for (i = 0; i < scatti; i++) {
        qemu_input_queue_btn(NULL, pulsante, true);
        qemu_input_queue_btn(NULL, pulsante, false);
    }
    qemu_input_event_sync();
}
