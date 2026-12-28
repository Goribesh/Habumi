# Third-party runtime DLL summary (108 DLLs)

Generated from `RUNTIME-INVENTORY.json` and installed MSYS2 CLANGARM64 `pacman -Qi` metadata.
All **108/108** DLLs are mapped and all **102/102** distinct referenced license files exist under `app/release/LICENSES/`.
Per-file copyright-holder harvesting and full MSYS2 corresponding-source archiving remain open (`completeAudit: false` in `RUNTIME-INVENTORY.json`).

## Key license clarifications

- **`mingw-w64-clang-aarch64-gmp` (`6.3.0-2`, `libgmp-10.dll`):** MSYS2 metadata states `LGPL3  GPL` without a GPL version. Upstream GMP 6.3.0 (`https://gmplib.org/`) dual-licenses `libgmp` under **`LGPL-3.0-or-later OR GPL-2.0-or-later`** (recipient choice; `COPYING.LESSERv3` / `COPYINGv2`), while demo/test programs in the source tarball use GPL-3.0 (`COPYING`).
- **`mingw-w64-clang-aarch64-lz4` (`1.10.0-1`, `liblz4.dll`):** MSYS2 metadata states `BSD  GPL2`. Upstream LZ4 1.10.0 licenses `lib/` (`liblz4.dll`) under **`BSD-2-Clause`** (`lib/LICENSE`, bundled as `MSYS2/mingw-w64-clang-aarch64-lz4/upstream-v1.10.0-lib-LICENSE`), while `programs/` CLI tools (not redistributed here) are GPL-2.0-or-later.
- **`mingw-w64-clang-aarch64-db` (`6.2.32-1`, `libdb-6.2.dll`):** MSYS2 metadata declares **`spdx:AGPL-3.0-or-later`** (Oracle Berkeley DB 6.x). In RC3, `qemu-nostro.exe` statically imports `libjack.dll`, which imports `libdb-6.2.dll`. Adding `--disable-jack` in `qemu/scripts/build-qemu.sh` (verified in isolated build `Qemu-NoJack-20261228`, `Audio drivers: dsound sdl`) removes `libjack.dll`, `libdb-6.2.dll`, `libsystre-0.dll` and `libtre-5.dll` from the runtime closure for future packages.

## Non-MSYS2 DLLs (4 DLLs / 3 sources)

| Package / Source | Version | DLL(s) | Declared license | Status | License file(s) |
| --- | --- | --- | --- | --- | --- |
| `Android SDK Platform-Tools` | `37.0.0-14910828` | `AdbWinApi.dll`, `AdbWinUsbApi.dll` | See notice | VERIFIED - identical to installed Android SDK Platform-Tools 37.0.0 | `ANDROID-PLATFORM-TOOLS-NOTICE.txt` |
| `Habumi native renderer / pinned upstream e80354b8` | `1.3.0 + native WSI patches` | `libvirglrenderer-1.dll` | MIT | REBUILT - isolated pinned-source release build | `VIRGLRENDERER-COPYING.txt` |
| `mmozeiko/build-mesa26.2.4` | `26.2.4` | `opengl32.dll` | See notice | MAINTAINER-VERIFIED - release-profile Mesa attribution provided | `MESA-NOTA.txt` |

## MSYS2 CLANGARM64 DLLs (104 DLLs / 83 packages)

### Copyleft (AGPL) (1 packages, 1 DLLs)

| Package | Version | DLL(s) | MSYS2 license | Upstream URL | License file(s) |
| --- | --- | --- | --- | --- | --- |
| `mingw-w64-clang-aarch64-db` | `6.2.32-1` | `libdb-6.2.dll` | `spdx:AGPL-3.0-or-later` | https://www.oracle.com/technetwork/database/database-technologies/berkeleydb/overview/index.html | `MSYS2/mingw-w64-clang-aarch64-db/db/LICENSE` |

### Copyleft (GPL / dual) (19 packages, 20 DLLs)

| Package | Version | DLL(s) | MSYS2 license | Upstream URL | License file(s) |
| --- | --- | --- | --- | --- | --- |
| `mingw-w64-clang-aarch64-dtc` | `1.7.2-3` | `libfdt-1.dll` | `spdx:GPL-2.0-or-later` | https://git.kernel.org/pub/scm/utils/dtc/dtc.git/ | `MSYS2/common/GPL-2.0.txt` |
| `mingw-w64-clang-aarch64-freetype` | `2.14.3-1` | `libfreetype-6.dll` | `spdx:GPL-2.0-or-later OR FTL` | https://www.freetype.org/ | `MSYS2/mingw-w64-clang-aarch64-freetype/freetype/FTL.TXT`, `MSYS2/mingw-w64-clang-aarch64-freetype/freetype/GPLv2.TXT` |
| `mingw-w64-clang-aarch64-gettext-runtime` | `1.0-1` | `libintl-8.dll` | `spdx:GPL-3.0-or-later AND LGPL-2.1-or-later` | https://www.gnu.org/software/gettext/ | `MSYS2/mingw-w64-clang-aarch64-gettext-runtime/gettext-runtime/COPYING`, `MSYS2/mingw-w64-clang-aarch64-gettext-runtime/gettext-runtime/intl/COPYING.LIB`, `MSYS2/mingw-w64-clang-aarch64-gettext-runtime/gettext-runtime/libasprintf/COPYING`, `MSYS2/mingw-w64-clang-aarch64-gettext-runtime/gettext-runtime/libasprintf/COPYING.LIB` |
| `mingw-w64-clang-aarch64-gmp` | `6.3.0-2` | `libgmp-10.dll` | `LGPL3  GPL` | https://gmplib.org/ | `MSYS2/common/GPL-2.0.txt`, `MSYS2/common/GPL-3.0.txt`, `MSYS2/common/LGPL-3.0.txt` |
| `mingw-w64-clang-aarch64-gnutls` | `3.8.13-3` | `libgnutls-30.dll` | `spdx:GPL-3.0-or-later  spdx:LGPL-2.1-or-later` | https://www.gnutls.org/ | `MSYS2/common/GPL-3.0.txt`, `MSYS2/common/LGPL-2.1.txt` |
| `mingw-w64-clang-aarch64-jack2` | `1.9.22-4` | `libjack.dll` | `spdx:GPL-2.0-or-later AND LGPL-2.1-or-later` | https://jackaudio.org/ | `MSYS2/mingw-w64-clang-aarch64-jack2/jack2/COPYING` |
| `mingw-w64-clang-aarch64-jbigkit` | `2.1-5` | `libjbig-0.dll` | `spdx:GPL-2.0` | https://www.cl.cam.ac.uk/~mgk25/jbigkit/ | `MSYS2/mingw-w64-clang-aarch64-jbigkit/jbigkit/COPYING` |
| `mingw-w64-clang-aarch64-lcms2` | `2.19.1-1` | `liblcms2-2.dll` | `spdx:MIT AND GPL-3.0-or-later` | https://www.littlecms.com/color-engine/ | `MSYS2/mingw-w64-clang-aarch64-lcms2/lcms2/LICENSE` |
| `mingw-w64-clang-aarch64-libiconv` | `1.19-1` | `libiconv-2.dll` | `spdx:LGPL-2.1-or-later  documentation:spdx:GPL-3.0-or-later` | https://www.gnu.org/software/libiconv/ | `MSYS2/mingw-w64-clang-aarch64-libiconv/libiconv/COPYING`, `MSYS2/mingw-w64-clang-aarch64-libiconv/libiconv/COPYING.LIB`, `MSYS2/mingw-w64-clang-aarch64-libiconv/libiconv/libcharset/COPYING.LIB` |
| `mingw-w64-clang-aarch64-libidn2` | `2.3.8-4` | `libidn2-0.dll` | `spdx:GPL-2.0-or-later  spdx:LGPL-3.0-or-later` | https://www.gnu.org/software/libidn/#libidn2 | `MSYS2/common/GPL-2.0.txt`, `MSYS2/common/LGPL-3.0.txt` |
| `mingw-w64-clang-aarch64-libnfs` | `6.0.2-1` | `libnfs-16.dll` | `spdx:BSD-2-Clause AND LGPL-2.1-or-later AND GPL-3.0-or-later` | https://github.com/sahlberg/libnfs/ | `MSYS2/mingw-w64-clang-aarch64-libnfs/libnfs/COPYING`, `MSYS2/mingw-w64-clang-aarch64-libnfs/libnfs/LICENCE-BSD.txt`, `MSYS2/mingw-w64-clang-aarch64-libnfs/libnfs/LICENCE-GPL-3.txt`, `MSYS2/mingw-w64-clang-aarch64-libnfs/libnfs/LICENCE-LGPL-2.1.txt` |
| `mingw-w64-clang-aarch64-libtasn1` | `4.21.0-1` | `libtasn1-6.dll` | `GPL3, LGPL` | https://www.gnu.org/software/libtasn1/ | `MSYS2/mingw-w64-clang-aarch64-libtasn1/libtasn1/COPYING`, `MSYS2/mingw-w64-clang-aarch64-libtasn1/libtasn1/COPYING.LESSERv2` |
| `mingw-w64-clang-aarch64-libunistring` | `1.4.2-1` | `libunistring-5.dll` | `spdx:LGPL-3.0-or-later OR GPL-3.0-or-later` | https://www.gnu.org/software/libunistring | `MSYS2/mingw-w64-clang-aarch64-libunistring/libunistring/LICENSE`, `MSYS2/mingw-w64-clang-aarch64-libunistring/libunistring/LICENSE.LIB` |
| `mingw-w64-clang-aarch64-lz4` | `1.10.0-1` | `liblz4.dll` | `BSD  GPL2` | https://lz4.github.io/lz4/ | `MSYS2/mingw-w64-clang-aarch64-lz4/upstream-v1.10.0-lib-LICENSE` |
| `mingw-w64-clang-aarch64-lzo2` | `2.10-3` | `liblzo2-2.dll` | `spdx:GPL-2.0-or-later` | https://www.oberhumer.com/opensource/lzo | `MSYS2/mingw-w64-clang-aarch64-lzo2/lzo2/LICENSE` |
| `mingw-w64-clang-aarch64-nettle` | `4.0-1` | `libhogweed-7.dll`, `libnettle-9.dll` | `spdx:GPL-2.0-or-later  spdx:LGPL-3.0-or-later` | https://www.lysator.liu.se/~nisse/nettle | `MSYS2/common/GPL-2.0.txt`, `MSYS2/common/LGPL-3.0.txt` |
| `mingw-w64-clang-aarch64-usbredir` | `0.15.0-1` | `libusbredirparser-1.dll` | `spdx:GPL-2.0-or-later AND LGPL-2.1-or-later` | https://www.spice-space.org/usbredir.html | `MSYS2/mingw-w64-clang-aarch64-usbredir/usbredir/COPYING`, `MSYS2/mingw-w64-clang-aarch64-usbredir/usbredir/COPYING.LIB` |
| `mingw-w64-clang-aarch64-xz` | `5.8.3-1` | `liblzma-5.dll` | `spdx:0BSD AND LGPL-2.1-or-later AND GPL-2.0-or-later` | https://tukaani.org/xz | `MSYS2/mingw-w64-clang-aarch64-xz/xz/COPYING`, `MSYS2/mingw-w64-clang-aarch64-xz/xz/COPYING.0BSD`, `MSYS2/mingw-w64-clang-aarch64-xz/xz/COPYING.GPLv2`, `MSYS2/mingw-w64-clang-aarch64-xz/xz/COPYING.GPLv3`, `MSYS2/mingw-w64-clang-aarch64-xz/xz/COPYING.LGPLv2.1` |
| `mingw-w64-clang-aarch64-zstd` | `1.5.7-2` | `libzstd.dll` | `spdx:BSD-3-Clause OR GPL-2.0-or-later` | https://facebook.github.io/zstd/ | `MSYS2/mingw-w64-clang-aarch64-zstd/zstd/LICENSE` |

### Weak copyleft (LGPL / MPL) (18 packages, 30 DLLs)

| Package | Version | DLL(s) | MSYS2 license | Upstream URL | License file(s) |
| --- | --- | --- | --- | --- | --- |
| `mingw-w64-clang-aarch64-atk` | `2.60.5-1` | `libatk-1.0-0.dll` | `spdx:LGPL-2.1-or-later` | https://gnome.pages.gitlab.gnome.org/at-spi2-core/atk/ | `MSYS2/mingw-w64-clang-aarch64-atk/at-spi2-core/COPYING` |
| `mingw-w64-clang-aarch64-cairo` | `1.18.4-4` | `libcairo-2.dll`, `libcairo-gobject-2.dll` | `spdx:LGPL-2.1-or-later OR MPL-1.1` | https://cairographics.org/ | `MSYS2/mingw-w64-clang-aarch64-cairo/cairo/COPYING` |
| `mingw-w64-clang-aarch64-fribidi` | `1.0.16-1` | `libfribidi-0.dll` | `spdx:LGPL-2.1-or-later` | https://github.com/fribidi/fribidi/ | `MSYS2/mingw-w64-clang-aarch64-fribidi/fribidi/COPYING` |
| `mingw-w64-clang-aarch64-gdk-pixbuf2` | `2.44.7-1` | `libgdk_pixbuf-2.0-0.dll` | `spdx:LGPL-2.1-or-later` | https://gitlab.gnome.org/GNOME/gdk-pixbuf | `MSYS2/mingw-w64-clang-aarch64-gdk-pixbuf2/gdk-pixbuf2/COPYING` |
| `mingw-w64-clang-aarch64-glib2` | `2.88.2-1` | `libgio-2.0-0.dll`, `libglib-2.0-0.dll`, `libgmodule-2.0-0.dll`, `libgobject-2.0-0.dll` | `spdx:LGPL-2.1-or-later` | https://gitlab.gnome.org/GNOME/glib | `MSYS2/mingw-w64-clang-aarch64-glib2/glib2/COPYING` |
| `mingw-w64-clang-aarch64-graphite2` | `1.3.15-1` | `libgraphite2.dll` | `spdx:LGPL-2.1-or-later` | https://github.com/silnrsi/graphite | `MSYS2/mingw-w64-clang-aarch64-graphite2/graphite2/COPYING`, `MSYS2/mingw-w64-clang-aarch64-graphite2/graphite2/LICENSE` |
| `mingw-w64-clang-aarch64-gst-plugins-base` | `1.28.5-1` | `libgstapp-1.0-0.dll` | `spdx:LGPL-2.1-or-later` | https://gstreamer.freedesktop.org/ | `MSYS2/common/LGPL-2.1.txt` |
| `mingw-w64-clang-aarch64-gstreamer` | `1.28.5-1` | `libgstbase-1.0-0.dll`, `libgstreamer-1.0-0.dll` | `spdx:LGPL-2.1-or-later` | https://gstreamer.freedesktop.org/ | `MSYS2/common/LGPL-2.1.txt` |
| `mingw-w64-clang-aarch64-gtk3` | `3.24.52-1` | `libgdk-3-0.dll`, `libgtk-3-0.dll` | `spdx:LGPL-2.1-or-later` | https://www.gtk.org/ | `MSYS2/mingw-w64-clang-aarch64-gtk3/gtk3/COPYING` |
| `mingw-w64-clang-aarch64-libcacard` | `2.8.1-2` | `libcacard-0.dll` | `spdx:LGPL-2.1-or-later` | https://gitlab.freedesktop.org/spice/libcacard | `MSYS2/mingw-w64-clang-aarch64-libcacard/libcacard/COPYING` |
| `mingw-w64-clang-aarch64-libdatrie` | `0.2.14-1` | `libdatrie-1.dll` | `LGPL` | https://linux.thai.net/projects/datrie | `MSYS2/mingw-w64-clang-aarch64-libdatrie/libdatrie/COPYING` |
| `mingw-w64-clang-aarch64-libssh` | `0.12.1-1` | `libssh.dll` | `spdx:LGPL-2.1-or-later` | https://www.libssh.org/ | `MSYS2/common/LGPL-2.1.txt` |
| `mingw-w64-clang-aarch64-libthai` | `0.1.30-1` | `libthai-0.dll` | `spdx:LGPL-2.1-or-later` | https://linux.thai.net/projects/libthai | `MSYS2/mingw-w64-clang-aarch64-libthai/libthai/COPYING` |
| `mingw-w64-clang-aarch64-libusb` | `1.0.30-1` | `libusb-1.0.dll` | `spdx:LGPL-2.1` | https://libusb.info/ | `MSYS2/mingw-w64-clang-aarch64-libusb/libusb/COPYING` |
| `mingw-w64-clang-aarch64-nspr` | `4.39-1` | `libnspr4.dll`, `libplc4.dll`, `libplds4.dll` | `spdx:MPL-2.0` | https://developer.mozilla.org/en-US/docs/Mozilla/Projects/NSPR | `MSYS2/mingw-w64-clang-aarch64-nspr/nspr/LICENSE` |
| `mingw-w64-clang-aarch64-nss` | `3.126-1` | `nss3.dll`, `nssutil3.dll` | `spdx:MPL-2.0` | https://firefox-source-docs.mozilla.org/security/nss/index.html | `MSYS2/mingw-w64-clang-aarch64-nss/nss/COPYING` |
| `mingw-w64-clang-aarch64-pango` | `1.58.0-1` | `libpango-1.0-0.dll`, `libpangocairo-1.0-0.dll`, `libpangoft2-1.0-0.dll`, `libpangowin32-1.0-0.dll` | `spdx:LGPL-2.1` | https://www.pango.org/ | `MSYS2/mingw-w64-clang-aarch64-pango/pango/COPYING` |
| `mingw-w64-clang-aarch64-spice` | `0.16.0-4` | `libspice-server-1.dll` | `spdx:LGPL-2.1-or-later` | https://www.spice-space.org/ | `MSYS2/mingw-w64-clang-aarch64-spice/spice/COPYING` |

### Custom notice (6 packages, 6 DLLs)

| Package | Version | DLL(s) | MSYS2 license | Upstream URL | License file(s) |
| --- | --- | --- | --- | --- | --- |
| `mingw-w64-clang-aarch64-bzip2` | `1.0.8-3` | `libbz2-1.dll` | `custom` | https://sourceware.org/bzip2/ | `MSYS2/mingw-w64-clang-aarch64-bzip2/bzip2/LICENSE` |
| `mingw-w64-clang-aarch64-cyrus-sasl` | `2.1.28-5` | `libsasl2-3.dll` | `custom` | https://www.cyrusimap.org/sasl/ | `MSYS2/mingw-w64-clang-aarch64-cyrus-sasl/cyrus-sasl/COPYING` |
| `mingw-w64-clang-aarch64-fontconfig` | `2.18.2-1` | `libfontconfig-1.dll` | `custom` | https://wiki.freedesktop.org/www/Software/fontconfig/ | `MSYS2/mingw-w64-clang-aarch64-fontconfig/fontconfig/COPYING` |
| `mingw-w64-clang-aarch64-libjpeg-turbo` | `3.2.0-1` | `libjpeg-8.dll` | `custom:BSD-like` | https://libjpeg-turbo.virtualgl.org/ | `MSYS2/mingw-w64-clang-aarch64-libjpeg-turbo/libjpeg-turbo/LICENSE.md`, `MSYS2/mingw-w64-clang-aarch64-libjpeg-turbo/libjpeg-turbo/README.md` |
| `mingw-w64-clang-aarch64-libpng` | `1.6.58-1` | `libpng16-16.dll` | `custom` | http://www.libpng.org/pub/png/libpng.html | `MSYS2/mingw-w64-clang-aarch64-libpng/libpng/LICENSE` |
| `mingw-w64-clang-aarch64-orc` | `0.4.42-1` | `liborc-0.4-0.dll` | `custom` | https://gstreamer.freedesktop.org/projects/orc.html | `MSYS2/mingw-w64-clang-aarch64-orc/orc/COPYING` |

### Permissive (39 packages, 47 DLLs)

| Package | Version | DLL(s) | MSYS2 license | Upstream URL | License file(s) |
| --- | --- | --- | --- | --- | --- |
| `mingw-w64-clang-aarch64-SDL2` | `2.32.10-1` | `SDL2.dll` | `spdx:Zlib` | https://libsdl.org/ | `MSYS2/mingw-w64-clang-aarch64-SDL2/SDL2/LICENSE.txt` |
| `mingw-w64-clang-aarch64-SDL2_image` | `2.8.12-1` | `SDL2_image.dll` | `spdx:Zlib` | https://github.com/libsdl-org/SDL_image | `MSYS2/mingw-w64-clang-aarch64-SDL2_image/SDL2_image/LICENSE.txt` |
| `mingw-w64-clang-aarch64-angleproject` | `2.1.r25748.890b5d8f-3` | `libEGL.dll`, `libGLESv2.dll` | `spdx:BSD-3-Clause` | http://angleproject.org/ | `MSYS2/mingw-w64-clang-aarch64-angleproject/angleproject/LICENSE` |
| `mingw-w64-clang-aarch64-aom` | `3.14.1-1` | `libaom.dll` | `spdx:BSD-2-Clause` | https://aomedia.org/ | `MSYS2/mingw-w64-clang-aarch64-aom/aom/LICENSE` |
| `mingw-w64-clang-aarch64-brotli` | `1.2.0-1` | `libbrotlicommon.dll`, `libbrotlidec.dll`, `libbrotlienc.dll` | `spdx:MIT` | https://github.com/google/brotli | `MSYS2/mingw-w64-clang-aarch64-brotli/brotli/LICENSE` |
| `mingw-w64-clang-aarch64-capstone` | `5.0.9-1` | `libcapstone.dll` | `spdx:BSD-3-Clause` | https://www.capstone-engine.org/ | `MSYS2/mingw-w64-clang-aarch64-capstone/capstone/LICENSE.TXT` |
| `mingw-w64-clang-aarch64-curl` | `8.21.0-2` | `libcurl-4.dll` | `spdx:MIT` | https://curl.se/ | `MSYS2/mingw-w64-clang-aarch64-curl/curl/LICENSE` |
| `mingw-w64-clang-aarch64-dav1d` | `1.5.4-1` | `libdav1d-7.dll` | `spdx:BSD-2-Clause` | https://code.videolan.org/videolan/dav1d | `MSYS2/mingw-w64-clang-aarch64-dav1d/dav1d/COPYING` |
| `mingw-w64-clang-aarch64-expat` | `2.8.2-1` | `libexpat-1.dll` | `spdx:MIT` | https://libexpat.github.io/ | `MSYS2/mingw-w64-clang-aarch64-expat/expat/COPYING` |
| `mingw-w64-clang-aarch64-harfbuzz` | `14.2.1-1` | `libharfbuzz-0.dll` | `spdx:MIT` | https://harfbuzz.github.io/ | `MSYS2/mingw-w64-clang-aarch64-harfbuzz/harfbuzz/COPYING` |
| `mingw-w64-clang-aarch64-lerc` | `4.1.1-1` | `libLerc.dll` | `spdx:Apache-2.0` | https://github.com/Esri/lerc | `MSYS2/mingw-w64-clang-aarch64-lerc/lerc/LICENSE` |
| `mingw-w64-clang-aarch64-libavif` | `1.4.2-1` | `libavif-16.dll` | `spdx:BSD-2-Clause` | https://github.com/AOMediaCodec/libavif | `MSYS2/mingw-w64-clang-aarch64-libavif/libavif/LICENSE` |
| `mingw-w64-clang-aarch64-libc++` | `22.1.8-1` | `libc++.dll` | `spdx:Apache-2.0 WITH LLVM-exception` | https://libcxx.llvm.org/ | `MSYS2/mingw-w64-clang-aarch64-libc++/libc++/LICENSE` |
| `mingw-w64-clang-aarch64-libdeflate` | `1.25-1` | `libdeflate.dll` | `spdx:MIT` | https://github.com/ebiggers/libdeflate | `MSYS2/mingw-w64-clang-aarch64-libdeflate/libdeflate/COPYING` |
| `mingw-w64-clang-aarch64-libepoxy` | `1.5.10-7` | `libepoxy-0.dll` | `spdx:MIT` | https://github.com/anholt/libepoxy | `MSYS2/mingw-w64-clang-aarch64-libepoxy/libepoxy/COPYING` |
| `mingw-w64-clang-aarch64-libffi` | `3.7.1-1` | `libffi-8.dll` | `spdx:MIT` | https://sourceware.org/libffi | `MSYS2/mingw-w64-clang-aarch64-libffi/libffi/LICENSE` |
| `mingw-w64-clang-aarch64-libjxl` | `0.12.0-1` | `libjxl.dll`, `libjxl_cms.dll` | `spdx:BSD-3-Clause` | https://jpeg.org/jpegxl/ | `MSYS2/mingw-w64-clang-aarch64-libjxl/libjxl/LICENSE` |
| `mingw-w64-clang-aarch64-libpsl` | `0.21.5-3` | `libpsl-5.dll` | `spdx:MIT` | https://rockdaboot.github.io/libpsl/ | `MSYS2/mingw-w64-clang-aarch64-libpsl/libpsl/COPYING` |
| `mingw-w64-clang-aarch64-libslirp` | `4.9.3-1` | `libslirp-0.dll` | `spdx:BSD-3-Clause` | https://gitlab.freedesktop.org/slirp/libslirp | `MSYS2/mingw-w64-clang-aarch64-libslirp/libslirp/COPYRIGHT` |
| `mingw-w64-clang-aarch64-libssh2` | `1.11.1-2` | `libssh2-1.dll` | `spdx:BSD-3-Clause` | https://libssh2.org/ | `MSYS2/mingw-w64-clang-aarch64-libssh2/libssh2/LICENSE` |
| `mingw-w64-clang-aarch64-libsystre` | `1.0.2-2` | `libsystre-0.dll` | `spdx:BSD-2-Clause` | https://github.com/msys2/MINGW-packages/tree/master/mingw-w64-libsystre | `MSYS2/mingw-w64-clang-aarch64-libsystre/libsystre/LICENSE` |
| `mingw-w64-clang-aarch64-libtiff` | `4.7.2-1` | `libtiff-6.dll` | `spdx:MIT` | https://libtiff.gitlab.io/libtiff/ | `MSYS2/mingw-w64-clang-aarch64-libtiff/libtiff/LICENSE.md` |
| `mingw-w64-clang-aarch64-libtre` | `0.9.0-2` | `libtre-5.dll` | `BSD` | https://github.com/laurikari/tre | `MSYS2/mingw-w64-clang-aarch64-libtre/libtre/LICENSE` |
| `mingw-w64-clang-aarch64-libwebp` | `1.6.0-1` | `libsharpyuv-0.dll`, `libwebp-7.dll`, `libwebpdemux-2.dll` | `spdx:BSD-3-Clause` | https://developers.google.com/speed/webp/ | `MSYS2/mingw-w64-clang-aarch64-libwebp/libwebp/COPYING` |
| `mingw-w64-clang-aarch64-libwinpthread` | `14.0.0.r220.gd999af622-1` | `libwinpthread-1.dll` | `spdx:MIT AND BSD-3-Clause-Clear` | https://www.mingw-w64.org/ | `MSYS2/mingw-w64-clang-aarch64-libwinpthread/libwinpthread/COPYING` |
| `mingw-w64-clang-aarch64-libyuv` | `1924.r2921.644251f25-1` | `libyuv.dll` | `spdx:BSD-3-Clause` | https://chromium.googlesource.com/libyuv/libyuv | `MSYS2/mingw-w64-clang-aarch64-libyuv/libyuv/LICENSE` |
| `mingw-w64-clang-aarch64-ncurses` | `6.6-4` | `libncursesw6.dll` | `spdx:MIT` | https://www.gnu.org/software/ncurses/ | `MSYS2/mingw-w64-clang-aarch64-ncurses/ncurses/LICENSE` |
| `mingw-w64-clang-aarch64-nghttp2` | `1.69.0-1` | `libnghttp2-14.dll` | `spdx:MIT` | https://nghttp2.org/ | `MSYS2/mingw-w64-clang-aarch64-nghttp2/nghttp2/COPYING` |
| `mingw-w64-clang-aarch64-nghttp3` | `1.17.0-1` | `libnghttp3-9.dll` | `spdx:MIT` | https://nghttp2.org/nghttp3/ | `MSYS2/mingw-w64-clang-aarch64-nghttp3/nghttp3/COPYING` |
| `mingw-w64-clang-aarch64-ngtcp2` | `1.24.0-1` | `libngtcp2-16.dll`, `libngtcp2_crypto_ossl-0.dll` | `spdx:MIT` | https://nghttp2.org/ngtcp2/ | `MSYS2/mingw-w64-clang-aarch64-ngtcp2/ngtcp2/COPYING` |
| `mingw-w64-clang-aarch64-openssl` | `3.6.3-1` | `libcrypto-3-arm64.dll`, `libssl-3-arm64.dll` | `spdx:Apache-2.0` | https://openssl-library.org | `MSYS2/mingw-w64-clang-aarch64-openssl/openssl/LICENSE` |
| `mingw-w64-clang-aarch64-opus` | `1.6.1-1` | `libopus-0.dll` | `spdx:BSD-3-Clause` | https://www.opus-codec.org/ | `MSYS2/mingw-w64-clang-aarch64-opus/opus/COPYING` |
| `mingw-w64-clang-aarch64-p11-kit` | `0.26.4-1` | `libp11-kit-0.dll` | `spdx:BSD-3-Clause` | https://p11-glue.freedesktop.org/p11-kit.html | `MSYS2/mingw-w64-clang-aarch64-p11-kit/upstream-0.26.4-COPYING` |
| `mingw-w64-clang-aarch64-pcre2` | `10.47-1` | `libpcre2-8-0.dll` | `spdx:BSD-3-Clause` | https://pcre.org/ | `MSYS2/mingw-w64-clang-aarch64-pcre2/pcre2/COPYING`, `MSYS2/mingw-w64-clang-aarch64-pcre2/pcre2/LICENCE.md` |
| `mingw-w64-clang-aarch64-pixman` | `0.46.4-3` | `libpixman-1-0.dll` | `spdx:MIT` | https://gitlab.freedesktop.org/pixman/pixman | `MSYS2/mingw-w64-clang-aarch64-pixman/pixman/COPYING` |
| `mingw-w64-clang-aarch64-rav1e` | `0.8.1-1` | `librav1e.dll` | `spdx:BSD-2-Clause` | https://github.com/xiph/rav1e/ | `MSYS2/mingw-w64-clang-aarch64-rav1e/rav1e/LICENSE` |
| `mingw-w64-clang-aarch64-snappy` | `1.2.2-2` | `libsnappy.dll` | `spdx:BSD-3-Clause` | https://github.com/google/snappy | `MSYS2/mingw-w64-clang-aarch64-snappy/upstream-1.2.2-COPYING` |
| `mingw-w64-clang-aarch64-svt-av1` | `4.2.0-1` | `libSvtAv1Enc-4.dll` | `spdx:BSD-3-Clause-Clear` | https://gitlab.com/AOMediaCodec/SVT-AV1 | `MSYS2/mingw-w64-clang-aarch64-svt-av1/svt-av1/LICENSE`, `MSYS2/mingw-w64-clang-aarch64-svt-av1/svt-av1/PATENTS.md` |
| `mingw-w64-clang-aarch64-zlib` | `1.3.2-2` | `zlib1.dll` | `spdx:Zlib` | https://www.zlib.net/ | `MSYS2/mingw-w64-clang-aarch64-zlib/zlib/LICENSE` |
