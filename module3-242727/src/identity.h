/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ALETHEIA_IDENTITY_H
#define ALETHEIA_IDENTITY_H

#include <stddef.h>

/* Capture a printable identity record for the source:
 *   file;<real-path>;size=<n>;inode=<n>;mtime=<iso>;dev=<maj>:<min>
 *   block;<real-path>;size=<n>;disk=<name>;vendor=..;model=..;serial=..;ro=<0|1>
 * Returns 0 on success, -1 if the source cannot be stat()ed. */
int identity_capture(const char *source, char *out, size_t cap);

/* Returns one of: "protected", "unprotected", "unsupported", "regular-file". */
const char *protection_state(const char *source, char *buf, size_t cap);

/* Returns 1 when source is a block device that is not protected. */
int protection_required(const char *source, char *state, size_t cap);

/* Return the whole-disk name for /dev/sdX or /dev/sdX1 into out. */
void identity_disk_name(const char *source, char *out, size_t cap);

#endif /* ALETHEIA_IDENTITY_H */
