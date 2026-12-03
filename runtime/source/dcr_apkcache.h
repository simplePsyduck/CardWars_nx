/* dcr_apkcache.h -- the APK's bytes kept in RAM (dcr_apkcache.c). MIT. */
#ifndef DCR_APKCACHE_H
#define DCR_APKCACHE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* The APK the cache serves (the runtime's boot sets it once the APK is found;
 * it never changes while the game runs). */
void dcr_apkcache_set_path(const char *real);
/* `real` (a translated path) is that APK. */
int dcr_apkcache_is_apk(const char *real);
/* Bytes of the APK at `off` into buf: >= 0, or -1 to read the ordinary way. */
ssize_t dcr_apkcache_read(uint64_t off, void *buf, size_t n);
/* The APK's size, or -1 if the cache cannot open it. */
long long dcr_apkcache_size(void);
/* One line in debug.log: how much came from RAM. */
void dcr_apkcache_report(void);

/* The port's last word on bytes read from the APK: buf holds n bytes of it
 * from `off`, as the game will see them; the port may overwrite some (same
 * length, so no offset in the zip moves). Called for every read of the APK
 * -- this cache, read() and pread()/mmap() of an APK fd (bionic_io.c), the
 * read-only fopen (bionic_stdio.c) -- and must be idempotent: a range can
 * pass twice. The default does nothing. Card Wars: cw_blueprint_fix.c. */
void port_apk_patch(uint64_t off, void *buf, size_t n);

#endif
