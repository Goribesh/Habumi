#!/bin/bash
# guest/appunti-guest/build.sh -- builds HabumiClipboard.apk.
#
# From MSYS2 or Git Bash, using an absolute path:
#   bash <root>/guest/appunti-guest/build.sh
#
# NO GRADLE. Just the bare SDK toolchain:
#   aapt2 link   turns the manifest into a codeless APK
#   javac        compiles .java into .class (JDK 25 with --release 11)
#   d8           turns .class into classes.dex
#   aapt add     adds classes.dex to the APK -- d8 cannot add to a zip
#   zipalign     4-byte alignment before signing
#   apksigner    platform signature
#
# THREE THINGS THAT COST TIME, recorded so we do not pay for them again:
#
# 1. java on PATH is a JRE 8. d8 and apksigner are compiled for a modern JVM
#    and fail with UnsupportedClassVersionError. For those two steps we set
#    JAVA_HOME to JDK 25; javac is called by absolute path.
# 2. javac 25 no longer accepts -bootclasspath. Use --release 11 with
#    android.jar on the classpath instead: java.* classes come from the
#    platform, android.* classes from the jar.
# 3. Manifest.permission.READ_CLIPBOARD_IN_BACKGROUND does not exist in the
#    public android.jar (the permission is signature|role and stays outside
#    the SDK). Write the string by hand in the manifest; the code never needs
#    to reference it.
set -euo pipefail

CARTELLA="$(cd "$(dirname "$0")" && pwd)"
# The Java steps are native Windows programs and do not understand /c/... .
# pwd -W returns the same path in Windows style with forward slashes, which
# works for both Windows tools and bash quoting.
CARTELLA_W="$(cd "$(dirname "$0")" && pwd -W)"

# SDK: pass via ANDROID_SDK, or look where Android Studio installs it.
SDK="${ANDROID_SDK:-$(cygpath -m "${LOCALAPPDATA:-$HOME}" 2>/dev/null || echo "$HOME")/Android/Sdk}"
BT="$SDK/build-tools/36.1.0"
ANDROID_JAR="$SDK/platforms/android-34/android.jar"
JDK="${JDK25:-C:/Program Files/Java/jdk-25.0.2}"

CHIAVI="$CARTELLA/chiavi"
CHIAVI_W="$CARTELLA_W/chiavi"
COSTR="$CARTELLA/build"
COSTR_W="$CARTELLA_W/build"
APK="$COSTR/HabumiClipboard.apk"
APK_W="$COSTR_W/HabumiClipboard.apk"

# Fingerprint of the AOSP platform testkey, the same key used to sign
# framework-res.apk inside system.img. If the signature does not match this,
# the app does not get READ_CLIPBOARD_IN_BACKGROUND and the whole feature is
# useless: that is why the check lives inside the build instead of separate docs.
IMPRONTA_ATTESA=c8a2e9bccf597c2fb6dc66bee293fc13f2fc47ec77bc6b2b0d52c11f51192ab8

echo "== 0. controllo degli attrezzi"
for f in "$BT/aapt2.exe" "$BT/aapt.exe" "$BT/d8.bat" "$BT/zipalign.exe" \
         "$BT/apksigner.bat" "$ANDROID_JAR" "$JDK/bin/javac.exe"; do
    [ -f "$f" ] || { echo "manca: $f"; exit 1; }
done

if [ ! -f "$CHIAVI/platform.pk8" ] || [ ! -f "$CHIAVI/platform.x509.pem" ]; then
    echo "MANCANO LE CHIAVI DI FIRMA."
    echo "Servono questi due file:"
    echo "    $CHIAVI/platform.pk8"
    echo "    $CHIAVI/platform.x509.pem"
    echo
    echo "Sono la testkey di piattaforma di AOSP, che si prende da"
    echo "build/target/product/security/ dell'albero AOSP. La cartella chiavi/"
    echo "e' in .gitignore: una chiave privata non si committa, nemmeno quando"
    echo "e' pubblica a monte."
    exit 1
fi

echo "== 1. pulizia"
rm -rf "$COSTR"
mkdir -p "$COSTR/classes"

echo "== 2. aapt2 link: il manifesto diventa un APK senza codice"
"$BT/aapt2.exe" link \
    --manifest "$CARTELLA_W/AndroidManifest.xml" \
    -I "$ANDROID_JAR" \
    -o "$COSTR_W/base.apk"

echo "== 3. javac (JDK 25, --release 11)"
# Use find instead of a hardcoded list: adding a class should not require
# remembering to update this script too.
SORGENTI=$(cd "$CARTELLA" && find src -name '*.java' | sed "s|^|$CARTELLA_W/|")
"$JDK/bin/javac.exe" \
    --release 11 \
    -Xlint:all \
    -classpath "$ANDROID_JAR" \
    -d "$COSTR_W/classes" \
    $SORGENTI

echo "== 4. d8: i .class diventano classes.dex"
CLASSI=$(cd "$COSTR" && find classes -name '*.class' | sed "s|^|$COSTR_W/|")
JAVA_HOME="$JDK" "$BT/d8.bat" \
    --release \
    --min-api 33 \
    --lib "$ANDROID_JAR" \
    --output "$COSTR_W" \
    $CLASSI

echo "== 5. aapt add: classes.dex entra nell'APK"
# The cd is not incidental: aapt add uses the path verbatim as the zip entry
# name, and a build/classes.dex entry would never be loaded by the runtime.
(cd "$COSTR" && "$BT/aapt.exe" add -f "$COSTR_W/base.apk" classes.dex >/dev/null)

echo "== 6. zipalign"
"$BT/zipalign.exe" -p -f 4 "$COSTR_W/base.apk" "$COSTR_W/allineato.apk"

echo "== 7. apksigner: firma di piattaforma"
JAVA_HOME="$JDK" "$BT/apksigner.bat" sign \
    --key "$CHIAVI_W/platform.pk8" \
    --cert "$CHIAVI_W/platform.x509.pem" \
    --min-sdk-version 33 \
    --out "$APK_W" \
    "$COSTR_W/allineato.apk"

echo "== 8. verifica della firma"
USCITA=$(JAVA_HOME="$JDK" "$BT/apksigner.bat" verify --print-certs "$APK_W")
echo "$USCITA"
if ! echo "$USCITA" | grep -qi "$IMPRONTA_ATTESA"; then
    echo
    echo "IMPRONTA SBAGLIATA. Attesa: $IMPRONTA_ATTESA"
    echo "L'APK non e' firmato con la chiave di piattaforma dell'immagine:"
    echo "READ_CLIPBOARD_IN_BACKGROUND non verra' concesso e l'app leggera'"
    echo "appunti vuoti senza dire perche'."
    exit 1
fi

echo
echo "FATTO: $APK"
