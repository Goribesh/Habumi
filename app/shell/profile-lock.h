/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HABUMI_PROFILO_LOCK_H
#define HABUMI_PROFILO_LOCK_H
#include <stdbool.h>
#include <windows.h>

/* Same exclusive file used by PowerShell maintenance. The file's presence
 * does not mean busy: its handle is what counts, released by Windows even if
 * the process terminates. The marker instead signals a recovery. */
static inline HANDLE profilo_lock_apri(void)
{
    return CreateFileA(".habumi-profile.lock", GENERIC_READ | GENERIC_WRITE,
                       0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

static inline bool profilo_recupero_pendente(void)
{
    return GetFileAttributesA("storage-maintenance.lock") != INVALID_FILE_ATTRIBUTES ||
           GetFileAttributesA("software-update.lock") != INVALID_FILE_ATTRIBUTES;
}
#endif
