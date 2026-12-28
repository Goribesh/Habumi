#!/bin/bash
# app/scripts/test-shell.sh -- le prove del guscio, senza VM.
#
# Va lanciato in MSYS2 CLANGARM64, non in Git Bash: 'clang' li' o non esiste o
# e' quello di un altro sottosistema. Con percorso assoluto, perche' quella
# shell parte dalla propria home:
#   MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc "bash <radice-del-progetto>/app/scripts/test-shell.sh"
set -euo pipefail
cd "$(dirname "$0")/../shell"

esito=0
for prova in log config vm dpi adb apk file drop archive clipboard-frame variants data hyperv app-target app-library; do
    if [ ! -f "test-$prova.c" ]; then
        continue
    fi
    # LE DIPENDENZE SONO LA DOCUMENTAZIONE ESEGUIBILE DEI CONFINI: se un modulo
    # comincia a chiamare qualcosa che non e' nella sua riga, la prova non compila.
    # E' cosi' che "drop.c non dipende da vm.c" resta vero invece di restare
    # scritto. log.c tira dentro archive.c dal 04/08/2026, quindi chi linka
    # il registro linka anche quello.
    extra="log.c archive.c"
    if [ "$prova" = "log" ]; then extra="archive.c"; fi
    # config.c chiama var_da_testo (variants.c) dalla riga "variante": chi
    # linka config.c, direttamente o dentro il proprio extra, deve linkare
    # anche variants.c, o il link fallisce con "undefined symbol: var_da_testo"
    # a prescindere da cosa la singola prova chiami davvero -- e' cosi' per
    # config stesso e per ognuna delle righe qui sotto che include config.c.
    if [ "$prova" = "config" ]; then extra="log.c archive.c variants.c"; fi
    if [ "$prova" = "vm" ]; then extra="log.c archive.c config.c adb.c variants.c commands.c dpi.c pipe.c session.c -lbcrypt"; fi
    if [ "$prova" = "dpi" ]; then extra="log.c archive.c config.c variants.c"; fi
    if [ "$prova" = "adb" ]; then extra="log.c archive.c config.c variants.c"; fi
    if [ "$prova" = "apk" ]; then extra="log.c archive.c config.c adb.c variants.c"; fi
    # file.c e archive.c non registrano e non eseguono: funzioni pure piu' due
    # chiamate a Win32, zero dipendenze dagli altri moduli del guscio.
    if [ "$prova" = "file" ]; then extra=""; fi
    if [ "$prova" = "archive" ]; then extra=""; fi
    # clipboard-frame.c e' PURO: niente Winsock, niente windows.h, niente moduli del
    # guscio -- solo <stdint.h> <stdbool.h> <string.h> <stddef.h>. Questa riga
    # vuota e' il confine reso eseguibile: il giorno che quel modulo chiamasse il
    # registro o aprisse un socket, la sua prova non compilerebbe. Il formato di
    # trama e la guardia contro l'eco si provano cosi' in millisecondi, senza VM
    # e senza emulatore, che e' l'unico modo per cui vengono provati davvero.
    if [ "$prova" = "clipboard-frame" ]; then extra=""; fi
    # variants.c e' PURO come clipboard-frame.c: niente Win32, niente rete, nessun
    # modulo del guscio. Questa riga vuota e' il confine reso eseguibile.
    if [ "$prova" = "variants" ]; then extra=""; fi
    # hyperv.c non dipende da NIENTE del guscio: carica una DLL di Windows e
    # legge un intero. Questa riga vuota e' il confine reso eseguibile -- il
    # giorno che quel modulo scrivesse nel registro, la sua prova non
    # compilerebbe, ed e' voluto: e' chiamato PRIMA che la finestra esista.
    if [ "$prova" = "hyperv" ]; then extra=""; fi
    if [ "$prova" = "app-target" ]; then extra=""; fi
    if [ "$prova" = "app-library" ]; then extra="app-target.c app-shortcut.c -lshell32 -lole32 -luuid -lgdi32"; fi
    # data.c tocca Win32 (tar.exe, GetFileAttributesA, MoveFileExA) e ORA
    # anche log.c: dati_sposta_con_riprova (condivisa con
    # variante_estrai_immagine in main.c, vedi il commento su di lei in
    # shell.h) scrive nel registro ogni tentativo di spostamento fallito e
    # riprovato -- cosa che dati_comando_estrai e dati_cartella_temp, le sole
    # funzioni pure di questo modulo, non facevano. log.c tira dentro
    # archive.c (vedi il commento generale sopra), quindi entrambi vanno
    # linkati.
    if [ "$prova" = "data" ]; then extra="log.c archive.c"; fi
    # drop.c registra, legge la Config, esegue adb e chiama i due moduli che
    # sanno installare e copiare. NON dipende da vm.c: lo stato gli arriva come
    # parametro, e per questo il guardiano si prova senza la macchina a stati.
    if [ "$prova" = "drop" ]; then extra="log.c archive.c config.c adb.c apk.c file.c variants.c"; fi
    # test-vm include vm.c per esercitare la seriale fra due lanci; non si
    # collega una seconda copia dello stesso modulo.
    modulo="$prova.c"
    if [ "$prova" = "vm" ]; then modulo=""; fi
    clang -std=c11 -Wall -Werror -o "test-$prova.exe" "test-$prova.c" $modulo $extra
    ./"test-$prova.exe" || esito=1
done
exit $esito
