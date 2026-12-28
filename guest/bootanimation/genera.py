#!/usr/bin/env python3
# guest/bootanimation/genera.py -- generates bootanimation.zip for Habumi.
#
# WHY A SCRIPT INSTEAD OF ONLY A BINARY IN THE REPO. An animation is ~70 images:
# committing them would make every diff unreadable and changing any parameter
# would require redoing everything by hand. The video is the source, the zip is
# the artifact -- like the rest of the project, where images are rebuilt rather
# than stored.
#
# FORMAT, and the two traps inside it:
#
#   1. THE ZIP MUST BE "STORED", uncompressed. Android mmaps the frames and
#      does not decompress them: a DEFLATE zip boots to a black screen with no
#      error anywhere.
#   2. desc.txt expects UNIX line endings and must come FIRST in the zip. Line
#      1 is "<width> <height> <fps>", then one line per part:
#         p <count> <pause in frames> <folder>
#      where count 0 means "loop forever".
#
# THE TWO COSTLY CHOICES, and the numbers behind them:
#
#   3. FRAMES ARE JPEG, NOT PNG. The zip ends up in the initramfs, which lives
#      ENTIRELY in RAM, and JPEGs do not compress further: whatever this weighs
#      stays in RAM for the whole lifetime of the VM. Lossless PNG at 1280x720
#      is 684 KB per frame, i.e. a 49 MB zip, which is not a price worth paying
#      for a boot animation.
#      The decoder is AOSP ImageDecoder, which accepts JPEG; if it ever stops
#      accepting it, the symptom is a silent black screen, and the fallback is
#      PNG at 640x360 (~12 MB), not full-resolution PNG.
#      For the same reason JPEG stays BASELINE: PIL only writes progressive if
#      asked, and we do not ask a boot decoder to handle it.
#   3b. QUALITY 85 AT 4:2:0, chosen from measurements on all 72 REAL frames (not
#      a sample: a three-frame sample underestimates by nearly half because
#      dark frames compress much better than the average). Full zip size:
#         4:4:4  q95 17.6  q90 12.0  q85 9.6  q80 8.0  q75 7.0  MB
#         4:2:0  q95 14.4  q90 10.0  q85 8.0  q80 6.8  q75 6.0  MB
#      q85 at 4:2:0 is the knee: below it you save little and degrade a lot,
#      and what degrades are dark gradients and glows -- exactly what this
#      video is made of. Subsampling is set explicitly because PIL's default
#      is not guaranteed across versions, and changing it shifts the zip size
#      by 2 MB without touching a line of code.
#   4. THE TAIL FADES INTO THE FIRST FRAME. The video is not cyclic and
#      bootanimation loops it forever: MEASURED mean luminance difference
#      between the last and first frame is 41.9, versus 7.5 between two
#      consecutive frames mid-video. Five and a half times higher, i.e. a
#      noticeable jump every six seconds across the 20-30 s boot. The last
#      CODA frames are blended toward frame 0 with increasing weight, closing
#      the loop without adding a single frame -- hence zero extra RAM.
#
# WHY BLENDING HAPPENS ON PNGs. ffmpeg extracts lossless PNGs to a temp
# directory and JPEG is written ONCE at the end: blending already-compressed
# JPEGs would recompress those frames twice, and the faded tail has the most
# delicate gradients.
#
# Usage:  python guest/bootanimation/genera.py [output-path] [video]
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

from PIL import Image

# 12 fps instead of the video's 24: halves frame count, hence halves RAM, and
# on a glow-based animation the difference is invisible.
FPS = 12
QUALITA = 85
# 2 = 4:2:0. Explicit on purpose: see note 3b at the top of this file.
SOTTOCAMPIONAMENTO = 2
CODA = 10

VIDEO = "Habumi_serpent_glowing_on_circuit_202608171755.mp4"


def estrai(video, dove):
    """Extract PNG frames at FPS, at the video's native resolution.

    No scaling: the guest runs at 2560x1600 and every pixel thrown away here is
    a pixel Android has to invent via upscaling."""
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg is None:
        sys.exit("FERMO: manca ffmpeg nel PATH (serve a estrarre i frame dal video)")
    subprocess.run(
        [ffmpeg, "-v", "error", "-y", "-i", video,
         "-vf", "fps=%d" % FPS, "-f", "image2",
         os.path.join(dove, "grezzo%04d.png")],
        check=True)
    # ffmpeg numbers from 1; alphabetical order is correct because the field is
    # zero-padded to a fixed width.
    frame = sorted(f for f in os.listdir(dove) if f.startswith("grezzo"))
    if len(frame) < 2 * CODA:
        sys.exit("FERMO: estratti %d frame, troppo pochi per una coda di %d"
                 % (len(frame), CODA))
    return [os.path.join(dove, f) for f in frame]


def chiudi_anello(frame):
    """Blend the last CODA frames toward the first, with increasing weight.

    The weight peaks at CODA/(CODA+1) rather than 1: the last frame stays
    distinct from the first, otherwise the loop would show the same image twice
    in a row."""
    primo = Image.open(frame[0]).convert("RGB")
    for j in range(CODA):
        i = len(frame) - CODA + j
        peso = (j + 1) / (CODA + 1)
        img = Image.open(frame[i]).convert("RGB")
        Image.blend(img, primo, peso).save(frame[i])


def genera(uscita, video):
    if not os.path.isfile(video):
        sys.exit("FERMO: manca il video %s" % video)
    os.makedirs(os.path.dirname(os.path.abspath(uscita)), exist_ok=True)

    temp = tempfile.mkdtemp(prefix="bootanim-")
    try:
        frame = estrai(video, temp)
        chiudi_anello(frame)

        larghezza, altezza = Image.open(frame[0]).size
        desc = "%d %d %d\np 0 0 part0\n" % (larghezza, altezza, FPS)

        # ZIP_STORED instead of ZIP_DEFLATED: see trap 1 at the top of this file.
        with zipfile.ZipFile(uscita, "w", zipfile.ZIP_STORED) as z:
            z.writestr("desc.txt", desc)
            for i, p in enumerate(frame):
                nome = os.path.join(temp, "frame%03d.jpg" % i)
                Image.open(p).convert("RGB").save(
                    nome, "JPEG", quality=QUALITA, optimize=True,
                    subsampling=SOTTOCAMPIONAMENTO, progressive=False)
                z.write(nome, "part0/frame%03d.jpg" % i)
    finally:
        shutil.rmtree(temp, ignore_errors=True)

    print("scritto %s (%d frame, %dx%d a %d fps, coda di %d, %.1f MB)"
          % (uscita, len(frame), larghezza, altezza, FPS, CODA,
             os.path.getsize(uscita) / 1048576))


if __name__ == "__main__":
    qui = os.path.dirname(os.path.abspath(__file__))
    genera(sys.argv[1] if len(sys.argv) > 1
           else os.path.join(qui, "bootanimation.zip"),
           sys.argv[2] if len(sys.argv) > 2 else os.path.join(qui, VIDEO))
