#!/bin/sh
# The guest virtio-snd driver stops sending audio and never restarts.
#
# SYMPTOM, MEASURED. With Spotify playing, after a few seconds:
#
#     /proc/asound/card0/pcm0p/sub0/status
#       state: RUNNING   delay: 1024   avail: 0   avail_max: 0
#       hw_ptr: 0        appl_ptr: 1024
#
# The app filled the entire buffer (appl_ptr = buffer_size = 1024 frames),
# ALSA started the stream, and the hardware did not consume EVEN ONE FRAME:
# hw_ptr stays zero forever. On the other side QEMU, polled 270 times per
# second, finds the TX queue EMPTY and writes zero bytes to the backend. The
# guest is not slow: it is stuck. To the user the song "advances in time with
# no sound", because time is tracked by the app, not the sound card.
#
# avail_max = 0 closes the case: it is the maximum free space ever observed
# since the stream was prepared. Had the stream played even a single period, it
# would be nonzero. This stream never worked: it was born dead.
#
# ROOT CAUSE. In virtsnd_pcm_msg_send() data does not go out a byte at a time:
# the driver accumulates into msg->length and submits the message only when the
# period is exact:
#
#     msg->length += n;
#     if (msg->length == period_bytes) { ...virtqueue_add_sgs()... }
#
# The check is EQUALITY. And msg->length is reset to zero in only one place in
# the entire driver: virtsnd_pcm_msg_complete(), i.e. when the message returns
# from the host. A message that accumulated a partial remainder and was never
# enqueued is never completed, hence never zeroed -- and virtsnd_pcm_prepare(),
# which resets hw_ptr, msg_count, and pcm_indirect, leaves it untouched:
#
#     vss->xfer_xrun = false;
#     vss->suspended = false;
#     vss->msg_count = 0;
#     memset(&vss->pcm_indirect, 0, sizeof(vss->pcm_indirect));
#
# On the next cycle that message starts from a leftover, the sum SKIPS PAST
# period_bytes instead of hitting it, and from then on that message is never
# sent again. If this happens to all messages in the buffer, nothing is ever
# sent: hw_ptr pinned at zero, matching measurements exactly.
#
# Messages survive the cycle because virtsnd_pcm_hw_free() only frees them if
# the queue is already empty ("If the queue is flushed, we can safely free the
# messages here"), and because a plain snd_pcm_prepare() after an XRUN does
# not even pass through hw_free.
#
# FIX. Zero the accumulated lengths in prepare, where the driver declares it
# is starting over -- right next to hw_ptr and msg_count, where this line
# belonged from the start.
#
# INSTRUMENTATION, and why it stays. Two dev_warn logs: one reports how many
# leftover lengths were found (if none are ever found, this diagnosis is wrong
# and must say so); the other flags when a full period was ready to send, the
# queue was empty, and nothing went out -- i.e. the observed fault. Both are
# rate-limited and print nothing when healthy: zero cost and the only way to
# notice from outside if the bug returns.
#
# IDEMPOTENT: re-running on an already-patched tree does nothing and exits 0.
set -eu

ALBERO="${1:-}"
if [ -z "$ALBERO" ] || [ ! -d "$ALBERO/sound/virtio" ]; then
    echo "uso: $0 <albero-del-kernel>"
    echo "     esempio: $0 \$HOME/linux-6.18.35"
    exit 1
fi

HDR="$ALBERO/sound/virtio/virtio_pcm.h"
MSG="$ALBERO/sound/virtio/virtio_pcm_msg.c"
OPS="$ALBERO/sound/virtio/virtio_pcm_ops.c"
for f in "$HDR" "$MSG" "$OPS"; do
    [ -f "$f" ] || { echo "FERMO: manca $f"; exit 1; }
done

fatto=0

# --- 1. prototype in the header ---------------------------------------------
if grep -q 'virtsnd_pcm_msg_azzera_lunghezze' "$HDR"; then
    echo "  1/4 prototipo: gia' presente"
else
    python3 - "$HDR" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
a = "unsigned int virtsnd_pcm_msg_pending_num(struct virtio_pcm_substream *vss);"
b = (a + "\n\n"
     "unsigned int virtsnd_pcm_msg_azzera_lunghezze(struct virtio_pcm_substream *vss);")
if a not in t:
    sys.exit("il prototipo di pending_num non e' nella forma attesa: albero diverso da 6.18?")
open(p, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))
PY
    echo "  1/4 prototipo: aggiunto"
    fatto=1
fi

# --- 2. function that zeroes the lengths ------------------------------------
if grep -q 'virtsnd_pcm_msg_azzera_lunghezze' "$MSG"; then
    echo "  2/4 funzione di azzeramento: gia' presente"
else
    python3 - "$MSG" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()
a = ("/**\n"
     " * virtsnd_pcm_msg_pending_num() - Returns the number of pending I/O messages.\n")
b = ("/**\n"
     " * virtsnd_pcm_msg_azzera_lunghezze() - winq: discard accumulated leftovers.\n"
     " * @vss: VirtIO PCM substream.\n"
     " *\n"
     " * msg->length is only zeroed in virtsnd_pcm_msg_complete(), i.e. only for\n"
     " * messages that went through the virtqueue. A message left with a partial\n"
     " * remainder never matches the equality check in virtsnd_pcm_msg_send()\n"
     " * again and is never sent. Called from prepare, where the substream starts\n"
     " * fresh.\n"
     " *\n"
     " * Context: Process context. Expects the VirtIO substream spinlock NOT held.\n"
     " * Return: Number of messages that still carried a leftover.\n"
     " */\n"
     "unsigned int virtsnd_pcm_msg_azzera_lunghezze(struct virtio_pcm_substream *vss)\n"
     "{\n"
     "\tunsigned int i;\n"
     "\tunsigned int sporchi = 0;\n"
     "\n"
     "\tguard(spinlock_irqsave)(&vss->lock);\n"
     "\n"
     "\tif (!vss->msgs)\n"
     "\t\treturn 0;\n"
     "\n"
     "\tfor (i = 0; i < vss->nmsgs; i++) {\n"
     "\t\tif (!vss->msgs[i] || !vss->msgs[i]->length)\n"
     "\t\t\tcontinue;\n"
     "\t\tvss->msgs[i]->length = 0;\n"
     "\t\tsporchi++;\n"
     "\t}\n"
     "\n"
     "\treturn sporchi;\n"
     "}\n"
     "\n") + a
if a not in t:
    sys.exit("il commento di pending_num non e' nella forma attesa")
open(p, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))
PY
    echo "  2/4 funzione di azzeramento: aggiunta"
    fatto=1
fi

# --- 3. warning when nothing is sent ----------------------------------------
if grep -Eq 'winq-snd: SID %u: (nessun messaggio|no message)' "$MSG"; then
    echo "  3/4 avviso in msg_send: gia' presente"
else
    python3 - "$MSG" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()

a1 = ("\tunsigned long start, end, i;\n"
      "\tunsigned int msg_count = vss->msg_count;\n")
b1 = ("\tunsigned long start, end, i;\n"
      "\tunsigned long byte_chiesti = bytes;\n"
      "\tunsigned int msg_count = vss->msg_count;\n")
if a1 not in t:
    sys.exit("le dichiarazioni di msg_send non sono nella forma attesa")
t = t.replace(a1, b1, 1)

a2 = ("\tif (msg_count == vss->msg_count)\n"
      "\t\treturn 0;\n")
b2 = ("\tif (msg_count == vss->msg_count) {\n"
      "\t\t/* winq: accumulating without sending is normal until the period is\n"
      "\t\t * full. It is NOT normal when a full period was ready to send and the\n"
      "\t\t * queue was already empty: there audio stopped and will not restart.\n"
      "\t\t */\n"
      "\t\tif (!vss->msg_count && byte_chiesti >= period_bytes)\n"
      "\t\t\tdev_warn_ratelimited(&vdev->dev,\n"
      "\t\t\t\t\"winq-snd: SID %u: nessun messaggio spedito con %lu byte "
      "pronti (periodo %lu, len[%lu]=%zu)\\n\",\n"
      "\t\t\t\tvss->sid, byte_chiesti, period_bytes, start,\n"
      "\t\t\t\tvss->msgs[start] ? vss->msgs[start]->length : 0);\n"
      "\t\treturn 0;\n"
      "\t}\n")
if a2 not in t:
    sys.exit("l'uscita anticipata di msg_send non e' nella forma attesa")
t = t.replace(a2, b2, 1)

open(p, "w", encoding="utf-8", newline="\n").write(t)
PY
    echo "  3/4 avviso in msg_send: aggiunto"
    fatto=1
fi

# --- 4. call in prepare -----------------------------------------------------
if grep -q 'virtsnd_pcm_msg_azzera_lunghezze' "$OPS"; then
    echo "  4/4 azzeramento in prepare: gia' presente"
else
    python3 - "$OPS" <<'PY'
import sys
p = sys.argv[1]
t = open(p, encoding="utf-8").read()

a1 = ("\tstruct virtio_device *vdev = vss->snd->vdev;\n"
      "\tstruct virtio_snd_msg *msg;\n"
      "\n"
      "\tif (!vss->suspended) {\n")
b1 = ("\tstruct virtio_device *vdev = vss->snd->vdev;\n"
      "\tstruct virtio_snd_msg *msg;\n"
      "\tunsigned int sporchi;\n"
      "\n"
      "\tif (!vss->suspended) {\n")
if a1 not in t:
    sys.exit("le dichiarazioni di prepare non sono nella forma attesa")
t = t.replace(a1, b1, 1)

a2 = ("\tvss->xfer_xrun = false;\n"
      "\tvss->suspended = false;\n"
      "\tvss->msg_count = 0;\n")
b2 = ("\tvss->xfer_xrun = false;\n"
      "\tvss->suspended = false;\n"
      "\tvss->msg_count = 0;\n"
      "\n"
      "\t/* winq: messages survive the stop/prepare cycle, along with any\n"
      "\t * partial remainder that forever prevents msg_send from hitting\n"
      "\t * period_bytes. Here the substream starts fresh: reset them too.\n"
      "\t */\n"
      "\tsporchi = virtsnd_pcm_msg_azzera_lunghezze(vss);\n"
      "\tif (sporchi)\n"
      "\t\tdev_warn(&vdev->dev,\n"
      "\t\t\t \"winq-snd: SID %u: %u messaggi con lunghezza residua, azzerati\\n\",\n"
      "\t\t\t vss->sid, sporchi);\n")
if a2 not in t:
    sys.exit("l'azzeramento in prepare non e' nella forma attesa")
t = t.replace(a2, b2, 1)

open(p, "w", encoding="utf-8", newline="\n").write(t)
PY
    echo "  4/4 azzeramento in prepare: aggiunto"
    fatto=1
fi

# --- 5. how much the workqueue costs ----------------------------------------
#
# WHY. Each period completion does not notify ALSA directly: it queues a work
# item (schedule_work on vss->elapsed_period) because snd_pcm_period_elapsed
# cannot be called while holding vss->lock. The cost of that deferral was never
# measured, and the math points to it: AudioFlinger spends ~100 ms on a
# 1024-frame write worth 21.3 ms of audio; that write waits for 4 periods, so
# ~25 ms per period vs the 5.3 ms due. The ~20 ms excess looks like workqueue
# latency.
#
# This is ONLY a measurement: it prints the average delay between completion
# and work execution. Remove it once the defect is closed.
if grep -q 'winq_stamp' "$HDR"; then
    echo "  5/5 misura della coda di lavoro: gia' presente"
else
    python3 - "$HDR" "$MSG" "$ALBERO/sound/virtio/virtio_pcm.c" <<'PY'
import sys
hdr, msg, pcm = sys.argv[1], sys.argv[2], sys.argv[3]

t = open(hdr, encoding="utf-8").read()
a = "\tstruct work_struct elapsed_period;"
if a not in t:
    sys.exit("il campo elapsed_period non e' nella forma attesa")
b = (a + "\n"
     "\t/* winq: workqueue delay measurement. Diagnostics only. */\n"
     "\tu64 winq_stamp;\n"
     "\tu64 winq_somma;\n"
     "\tunsigned int winq_n;")
open(hdr, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))

t = open(msg, encoding="utf-8").read()
a = ("\tif (vss->xfer_enabled) {\n"
     "\t\tstruct snd_pcm_runtime *runtime = vss->substream->runtime;\n")
if a not in t:
    sys.exit("il ramo xfer_enabled di msg_complete non e' nella forma attesa")
b = ("\tif (vss->xfer_enabled) {\n"
     "\t\tstruct snd_pcm_runtime *runtime = vss->substream->runtime;\n"
     "\n"
     "\t\t/* winq: when the period actually completed. */\n"
     "\t\tvss->winq_stamp = ktime_get_ns();\n")
open(msg, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))

t = open(pcm, encoding="utf-8").read()
a = ("\tstruct virtio_pcm_substream *vss =\n"
     "\t\tcontainer_of(work, struct virtio_pcm_substream, elapsed_period);\n"
     "\n"
     "\tsnd_pcm_period_elapsed(vss->substream);")
if a not in t:
    sys.exit("virtsnd_pcm_period_elapsed non e' nella forma attesa")
b = ("\tstruct virtio_pcm_substream *vss =\n"
     "\t\tcontainer_of(work, struct virtio_pcm_substream, elapsed_period);\n"
     "\n"
     "\t/* winq: elapsed time between period completion and when the workqueue\n"
     "\t * finally ran us. At 48 kHz with 256-frame periods the budget is 5333 us:\n"
     "\t * if the average approaches or exceeds that value, the deferral is the\n"
     "\t * bottleneck.\n"
     "\t */\n"
     "\tif (vss->winq_stamp) {\n"
     "\t\tvss->winq_somma += ktime_get_ns() - vss->winq_stamp;\n"
     "\t\tvss->winq_stamp = 0;\n"
     "\t\tif (++vss->winq_n >= 200) {\n"
     "\t\t\tdev_info(&vss->snd->vdev->dev,\n"
     "\t\t\t\t \"winq-snd: SID %u: ritardo medio della coda di lavoro %llu us su %u periodi (budget 5333 us)\\n\",\n"
     "\t\t\t\t vss->sid, vss->winq_somma / vss->winq_n / 1000,\n"
     "\t\t\t\t vss->winq_n);\n"
     "\t\t\tvss->winq_somma = 0;\n"
     "\t\t\tvss->winq_n = 0;\n"
     "\t\t}\n"
     "\t}\n"
     "\n"
     "\tsnd_pcm_period_elapsed(vss->substream);")
open(pcm, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))
PY
    echo "  5/5 misura della coda di lavoro: aggiunta"
    fatto=1
fi

# --- 6. one period_elapsed per period, advancing the pointer by one ---------
#
# THE DEFECT, and why it is this one. Caught red-handed with Spotify:
#
#     state: RUNNING   avail: 0   hw_ptr: 1024   appl_ptr: 2048
#     QEMU: coda_qemu=vuota  virtqueue=vuota  (nessuna bussata persa)
#
# hw_ptr stopped at EXACTLY buffer_size. Not a coincidence: that is the
# signature.
#
# The driver feeds the virtqueue from the .ack callback, which goes through
# snd_pcm_indirect_playback_transfer(). That copies only while:
#
#     while (rec->hw_ready < rec->hw_buffer_size && rec->sw_ready > 0)
#
# and hw_ready decreases inside snd_pcm_indirect_playback_pointer():
#
#     int diff = ptr - rec->hw_io;
#     if (diff) { ...; rec->hw_ready -= diff; }
#
# where ptr is vss->hw_ptr, which virtsnd_pcm_msg_complete() WRAPS:
#
#     if (vss->hw_ptr >= vss->buffer_bytes)
#             vss->hw_ptr -= vss->buffer_bytes;
#
# If a FULL buffer completes between two pointer reads, ptr wraps back to its
# previous value: diff = 0, hw_ready stays at hw_buffer_size, and the while
# condition is false forever. No copies, no virtsnd_pcm_msg_send(), empty
# virtqueue, pinned hw_ptr. The app fills the ALSA buffer and blocks in write;
# AudioFlinger eventually gives up and reopens; and since the card has ONLY
# ONE playback substream, the frozen one keeps it busy and every subsequent
# open fails -- hence the HAL's "Failed to open pcm_out after 100 tries", which
# is the consequence.
#
# WHY A FULL BUFFER COMPLETES BETWEEN TWO READS. schedule_work() is idempotent:
# if the work is already queued, later calls do nothing. With 4 periods in
# flight all 4 can complete before the work runs ONCE, at which point hw_ptr
# has advanced by 4 x period = buffer. Workqueue latency is not the culprit
# (measured: 28-272 us out of a 5333 us budget): what matters is how many
# TIMES it runs, not when.
#
# FIX. Count completed periods and call snd_pcm_period_elapsed once for each,
# advancing a reported pointer by ONE period at a time. That way diff is always
# period_bytes, never zero, and hw_ready decreases as intended. The reported
# pointer chases vss->hw_ptr and matches it in steady state: it does not
# invent positions, it delivers them one at a time instead of all at once.
if grep -q 'winq_riportato' "$HDR"; then
    echo "  6/6 un period_elapsed per periodo: gia' presente"
else
    python3 - "$HDR" "$MSG" "$ALBERO/sound/virtio/virtio_pcm.c" "$OPS" <<'PY'
import sys
hdr, msg, pcm, ops = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]

t = open(hdr, encoding="utf-8").read()
a = "\tu64 winq_stamp;"
if a not in t:
    sys.exit("manca il campo winq_stamp: applicare prima il punto 5")
b = ("\t/* winq: periods completed and not yet reported to ALSA, and the\n"
     "\t * already-reported position. See step 6 of the patch.\n"
     "\t */\n"
     "\tunsigned int winq_pendenti;\n"
     "\tunsigned int winq_riportato;\n" + a)
open(hdr, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))

t = open(msg, encoding="utf-8").read()
a = "\t\tvss->winq_stamp = ktime_get_ns();\n"
if a not in t:
    sys.exit("manca la marcatura del punto 5 in msg_complete")
b = (a + "\t\tvss->winq_pendenti++;\n")
open(msg, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))

t = open(pcm, encoding="utf-8").read()
a = "\tsnd_pcm_period_elapsed(vss->substream);\n}"
if a not in t:
    sys.exit("la coda di virtsnd_pcm_period_elapsed non e' nella forma attesa")
b = ("\t/* winq: one per period. Reporting them all at once advances the pointer\n"
     "\t * by an entire buffer, and snd_pcm_indirect_playback_pointer reads\n"
     "\t * diff = 0 because hw_ptr wraps: it never recovers from there.\n"
     "\t */\n"
     "\tfor (;;) {\n"
     "\t\tunsigned int periodo = snd_pcm_lib_period_bytes(vss->substream);\n"
     "\t\tunsigned int buffer = vss->buffer_bytes;\n"
     "\n"
     "\t\tscoped_guard(spinlock_irqsave, &vss->lock) {\n"
     "\t\t\tif (!vss->winq_pendenti || !periodo || !buffer)\n"
     "\t\t\t\treturn;\n"
     "\t\t\tvss->winq_pendenti--;\n"
     "\t\t\tvss->winq_riportato += periodo;\n"
     "\t\t\tif (vss->winq_riportato >= buffer)\n"
     "\t\t\t\tvss->winq_riportato -= buffer;\n"
     "\t\t}\n"
     "\n"
     "\t\tsnd_pcm_period_elapsed(vss->substream);\n"
     "\t}\n"
     "}")
open(pcm, "w", encoding="utf-8", newline="\n").write(t.replace(a, b, 1))

t = open(ops, encoding="utf-8").read()
a = ("\treturn snd_pcm_indirect_playback_pointer(substream,\n"
     "\t\t&vss->pcm_indirect,\n"
     "\t\tvss->hw_ptr);")
if a not in t:
    sys.exit("virtsnd_pcm_pb_pointer non e' nella forma attesa")
b = ("\t/* winq: the REPORTED position, advancing one period at a time.\n"
     "\t * vss->hw_ptr may already have wrapped a full buffer, in which case the\n"
     "\t * helper would compute diff = 0 and never free any space.\n"
     "\t */\n"
     "\treturn snd_pcm_indirect_playback_pointer(substream,\n"
     "\t\t&vss->pcm_indirect,\n"
     "\t\tvss->winq_riportato);")
t = t.replace(a, b, 1)

a2 = "\tsporchi = virtsnd_pcm_msg_azzera_lunghezze(vss);"
if a2 not in t:
    sys.exit("manca la chiamata del punto 4 in prepare")
b2 = ("\tvss->winq_pendenti = 0;\n"
      "\tvss->winq_riportato = 0;\n"
      "\n" + a2)
t = t.replace(a2, b2, 1)
open(ops, "w", encoding="utf-8", newline="\n").write(t)
PY
    echo "  6/6 un period_elapsed per periodo: aggiunto"
    fatto=1
fi

# Also migrate already-patched trees: the original runtime strings were Italian.
python3 - "$MSG" "$OPS" "$ALBERO/sound/virtio/virtio_pcm.c" <<'PY'
import sys
traduzioni = {
    "winq-snd: SID %u: nessun messaggio spedito con %lu byte pronti (periodo %lu, len[%lu]=%zu)":
        "winq-snd: SID %u: no message sent with %lu bytes ready (period %lu, len[%lu]=%zu)",
    "winq-snd: SID %u: %u messaggi con lunghezza residua, azzerati":
        "winq-snd: SID %u: reset %u messages with residual lengths",
    "winq-snd: SID %u: ritardo medio della coda di lavoro %llu us su %u periodi (budget 5333 us)":
        "winq-snd: SID %u: average workqueue delay %llu us over %u periods (budget 5333 us)",
}
for percorso in sys.argv[1:]:
    with open(percorso, encoding="utf-8") as f:
        prima = f.read()
    dopo = prima
    for vecchio, nuovo in traduzioni.items():
        dopo = dopo.replace(vecchio, nuovo)
    if dopo != prima:
        with open(percorso, "w", encoding="utf-8", newline="\n") as f:
            f.write(dopo)
        print("  runtime messages translated:", percorso)
PY

if [ "$fatto" = 0 ]; then
    echo "=== virtio-snd: albero gia' a posto, niente da fare"
else
    echo "=== virtio-snd: albero modificato"
fi
