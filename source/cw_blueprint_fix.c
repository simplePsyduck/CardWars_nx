/* cw_blueprint_fix.c -- the Fionna & Cake level 24 fix (quest 5039, Gunter),
 * applied to the game's data as it is read, never to the player's APK.
 *
 * THE BUG (in every 1.12.8 APK; found by Thecris28, Card-Wars-ARM64-Android-
 * Port; ThugRod/CardWarsOriginal issue #18). StreamingAssets/Blueprints:
 *   db_Leaders.json     Leader_Gunter_FC  "CharacterID":"Gunter02"
 *       no character Gunter02 exists: CharacterDataManager.GetCharacterData()
 *       indexes its dictionary directly, KeyNotFoundException in
 *       GameState.SetCharacters, and the quest loads to a black screen.
 *   db_Characters.json  GunterFC          Fidget / PlayRare / PlayRareLastCard
 *       name GunterFC_* face clips that are not in the game
 *       (CharacterFaceAnim has only the Gunter_* ones).
 * THE FIX, as in the issue: CharacterID GunterFC, and the three clips the
 * Gunter_* ones.
 *
 * HOW. Unity reads StreamingAssets straight out of the APK (TFUtils.
 * GetJsonFileContent -> WWW on jar:file://...base.apk!/assets/...), and every
 * byte it reads from the APK passes the runtime's port_apk_patch() hook (the
 * RAM cache, read, pread/mmap, the read-only fopen: dcr_apkcache.c,
 * bionic_io.c). At boot this file reads the APK's zip directory, finds the
 * two entries and, inside the Leader_Gunter_FC and GunterFC rows only, the
 * bytes to change. Every edit keeps its length (a shorter clip name is padded
 * with spaces after its closing quote, which JSON allows and JsonFx skips),
 * so no offset or size in the zip moves: the hook just overwrites those bytes
 * in whatever the game reads -- and the entry's CRC-32 (local header, central
 * directory, data descriptor), set to the corrected text's, for a zip reader
 * that checks it. Nothing is written anywhere, the APK stays as
 * the player made it, and no game data is in this repository -- only the
 * names to look for.
 *
 * Two other ways the same text can arrive are covered too:
 *  - an entry stored DEFLATED (a repacked APK): libunity inflates it with the
 *    runtime's inflate (bionic_zlib.c), whose port_inflate_out() hook sees the
 *    output; the same edits are made there, by content (each searched string
 *    is unique in the game's data). Only switched on when such an entry is
 *    found.
 *  - a loose copy in the persistent data folder (<files>/Contents/Blueprints/
 *    ..., which GetStreamingAssetsFile prefers to the APK when it exists):
 *    port_file_replace() hands the game the edited text from memory.
 *
 * An APK that already carries the fix (a later release) has none of the old
 * strings: nothing is patched, one log line says so. [compat] fix_fc_level24
 * in config.ini turns all of this off. MIT.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "cw_config.h"
#include "util.h"

int cw_blueprint_fix_init(const char *apk);

/* ------------------------------------------------------------- the edits */
typedef struct {
  const char *file;   /* entry name ends with "Blueprints/" file */
  const char *row;    /* the row's id, as in the file: the edit stays inside it */
  const char *from;   /* exact bytes */
  const char *to;     /* the same length */
} Edit;

static const Edit k_edits[] = {
    {"db_Leaders.json", "\"ID\":\"Leader_Gunter_FC\"", "\"CharacterID\":\"Gunter02\"", "\"CharacterID\":\"GunterFC\""},
    {"db_Characters.json", "\"ID\":\"GunterFC\"", "\"GunterFC_Fidget\"", "\"Gunter_Fidget\"  "},
    {"db_Characters.json", "\"ID\":\"GunterFC\"", "\"GunterFC_PlayRare\"", "\"Gunter_PlayRare\"  "},
    {"db_Characters.json", "\"ID\":\"GunterFC\"", "\"GunterFC_PlayRareLastCard\"", "\"Gunter_PlayRareLastCard\"  "},
};
#define N_EDITS (sizeof k_edits / sizeof k_edits[0])
#define MAX_FROM 40 /* longer than every k_edits[].from */

static const char *const k_files[] = {"db_Leaders.json", "db_Characters.json"};
#define N_FILES (sizeof k_files / sizeof k_files[0])

static int enabled(void) {
  const CwConfig *c = cw_config();
  return !c || c->fix_fc_level24;
}

/* memmem, which newlib may not declare. */
static const char *find(const char *h, size_t hn, const char *n, size_t nn) {
  if (nn == 0 || hn < nn)
    return NULL;
  for (const char *p = h, *end = h + hn - nn; p <= end; p++) {
    p = memchr(p, n[0], (size_t)(end - p) + 1);
    if (!p)
      return NULL;
    if (!memcmp(p, n, nn))
      return p;
  }
  return NULL;
}

/* The row of `buf` that holds `row`: [*a, *b), between the '{' before it and
 * the '}' after it (the rows are flat objects of strings). */
static int row_span(const char *buf, size_t len, const char *row, size_t *a, size_t *b) {
  const char *id = find(buf, len, row, strlen(row));
  if (!id)
    return 0;
  const char *s = id;
  while (s > buf && *s != '{')
    s--;
  const char *e = memchr(id, '}', (size_t)(buf + len - id));
  *a = (size_t)(s - buf);
  *b = e ? (size_t)(e - buf) + 1 : len;
  return 1;
}

/* Calls put(off, edit) for each edit of `file` found in text[0, len), inside
 * its row. Returns how many were found. */
static int locate(const char *file, const char *text, size_t len, void (*put)(size_t, const Edit *, void *),
                  void *ctx) {
  int found = 0;
  for (size_t i = 0; i < N_EDITS; i++) {
    const Edit *e = &k_edits[i];
    size_t a, b;
    if (strcmp(e->file, file) || !row_span(text, len, e->row, &a, &b))
      continue;
    const char *p = find(text + a, b - a, e->from, strlen(e->from));
    if (p) {
      put((size_t)(p - text), e, ctx);
      found++;
    }
  }
  return found;
}

/* ------------------------------------------------ patches at APK offsets */
#define MAX_PATCHES 24
#define MAX_TO 32 /* longer than every k_edits[].to */
static struct {
  uint64_t off;
  uint32_t len;
  uint8_t to[MAX_TO];
} g_patch[MAX_PATCHES];
static int g_npatch;
static uint64_t g_lo = UINT64_MAX, g_hi; /* [lo, hi): all patched bytes */
static int g_inflate_on;                /* a target entry is deflated */

static void add_patch(uint64_t off, const void *to, uint32_t n) {
  if (g_npatch >= MAX_PATCHES || n > MAX_TO)
    return;
  g_patch[g_npatch].off = off;
  g_patch[g_npatch].len = n;
  memcpy(g_patch[g_npatch].to, to, n);
  g_npatch++;
  if (off < g_lo)
    g_lo = off;
  if (off + n > g_hi)
    g_hi = off + n;
}

/* ctx: the entry's text (edited in place too, for its CRC) and its offset. */
typedef struct {
  char *text;
  uint64_t data;
} EntryCtx;

static void put_apk(size_t off, const Edit *e, void *ctx) {
  EntryCtx *c = ctx;
  uint32_t n = (uint32_t)strlen(e->to);
  memcpy(c->text + off, e->to, n);
  add_patch(c->data + off, e->to, n);
}

static uint32_t crc32_of(const char *p, size_t n) {
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) {
    c ^= (uint8_t)p[i];
    for (int k = 0; k < 8; k++)
      c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
  }
  return ~c;
}

/* The runtime's hook (dcr_apkcache.h): buf holds n bytes of the APK from
 * `off`. Read-only after boot, so no lock. */
void port_apk_patch(uint64_t off, void *buf, size_t n) {
  if (!g_npatch || off >= g_hi || off + n <= g_lo)
    return;
  for (int i = 0; i < g_npatch; i++) {
    uint64_t ps = g_patch[i].off, pe = ps + g_patch[i].len;
    uint64_t s = ps > off ? ps : off, e = pe < off + n ? pe : off + n;
    if (s < e)
      memcpy((uint8_t *)buf + (s - off), g_patch[i].to + (s - ps), (size_t)(e - s));
  }
}

/* ------------------------------------------------------ the zip directory */
static uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static int read_at(FILE *f, uint64_t off, void *buf, size_t n) {
  return fseeko(f, (off_t)off, SEEK_SET) == 0 && fread(buf, 1, n, f) == n;
}

/* Which of k_files the entry name is ("assets/Blueprints/<file>"), or -1. */
static int target_of(const char *name, size_t n) {
  static const char dir[] = "Blueprints/";
  for (size_t i = 0; i < N_FILES; i++) {
    size_t fl = strlen(k_files[i]), dl = sizeof dir - 1;
    if (n >= fl + dl && !memcmp(name + n - fl, k_files[i], fl) && !memcmp(name + n - fl - dl, dir, dl) &&
        (n == fl + dl || name[n - fl - dl - 1] == '/'))
      return (int)i;
  }
  return -1;
}

/* One entry: a stored one gets its patches at APK offsets; a deflated one
 * turns the inflate hook on. */
static void scan_entry(FILE *f, const char *file, int method, uint32_t csize, uint32_t usize, uint64_t lho,
                       uint64_t cdh) {
  uint8_t lh[30];
  if (!read_at(f, lho, lh, sizeof lh) || le32(lh) != 0x04034b50) {
    debugPrintf("[fix] %s: bad local header at 0x%llx\n", file, (unsigned long long)lho);
    return;
  }
  uint64_t data = lho + 30 + le16(lh + 26) + le16(lh + 28);
  if (method == 8) {
    g_inflate_on = 1;
    debugPrintf("[fix] %s is deflated in this APK: patched as it is inflated\n", file);
    return;
  }
  if (method != 0 || csize != usize || usize > (8u << 20)) {
    debugPrintf("[fix] %s: method %d, %u bytes: left alone\n", file, method, (unsigned)usize);
    return;
  }
  char *text = malloc(usize ? usize : 1);
  if (!text || !read_at(f, data, text, usize)) {
    free(text);
    debugPrintf("[fix] %s: cannot read it\n", file);
    return;
  }
  int before = g_npatch;
  EntryCtx ctx = {text, data};
  int n = locate(file, text, usize, put_apk, &ctx);
  if (n) {
    /* the corrected text's CRC-32, wherever the zip keeps the entry's */
    uint32_t crc = crc32_of(text, usize);
    uint8_t le[4] = {(uint8_t)crc, (uint8_t)(crc >> 8), (uint8_t)(crc >> 16), (uint8_t)(crc >> 24)};
    add_patch(lho + 14, le, 4);
    add_patch(cdh + 16, le, 4);
    if (le16(lh + 6) & 8) { /* a data descriptor after the data, its signature optional */
      uint8_t sig[4];
      int has_sig = read_at(f, data + csize, sig, 4) && le32(sig) == 0x08074b50;
      add_patch(data + csize + (has_sig ? 4 : 0), le, 4);
    }
    debugPrintf("[fix] %s: %d edit(s) at APK 0x%llx.., CRC-32 now %08x\n", file, n,
                (unsigned long long)g_patch[before].off, (unsigned)crc);
  } else {
    debugPrintf("[fix] %s: nothing to fix (an APK that has the fix already?)\n", file);
  }
  free(text);
}

/* At boot, before the game reads anything: finds the edits in the APK. */
int cw_blueprint_fix_init(const char *apk) {
  if (!enabled()) {
    debugPrintf("[fix] Fionna & Cake level 24 fix off ([compat] fix_fc_level24)\n");
    return 0;
  }
  FILE *f = apk ? fopen(apk, "rb") : NULL;
  if (!f) {
    debugPrintf("[fix] cannot open the APK: Fionna & Cake level 24 left as it is\n");
    return -1;
  }
  /* The end-of-central-directory record: in the last 64 KB + 22 bytes. */
  fseeko(f, 0, SEEK_END);
  uint64_t size = (uint64_t)ftello(f);
  size_t tail = size < 65557 ? (size_t)size : 65557;
  uint8_t *t = malloc(tail);
  uint64_t cd = 0, cd_size = 0;
  uint32_t entries = 0;
  if (t && read_at(f, size - tail, t, tail))
    for (size_t i = tail - 22 + 1; i-- > 0;)
      if (le32(t + i) == 0x06054b50) {
        entries = le16(t + i + 10);
        cd_size = le32(t + i + 12);
        cd = le32(t + i + 16);
        break;
      }
  free(t);
  uint8_t *dir = cd_size && cd + cd_size <= size ? malloc((size_t)cd_size) : NULL;
  if (!dir || !read_at(f, cd, dir, (size_t)cd_size)) {
    free(dir);
    fclose(f);
    debugPrintf("[fix] the APK's zip directory is unreadable: level 24 left as it is\n");
    return -1;
  }
  int seen = 0;
  for (size_t p = 0, k = 0; k < entries && p + 46 <= cd_size; k++) {
    const uint8_t *h = dir + p;
    if (le32(h) != 0x02014b50)
      break;
    size_t nl = le16(h + 28), xl = le16(h + 30), cl = le16(h + 32);
    if (p + 46 + nl > cd_size)
      break;
    int which = target_of((const char *)h + 46, nl);
    if (which >= 0) {
      seen++;
      scan_entry(f, k_files[which], (int)le16(h + 10), le32(h + 20), le32(h + 24), le32(h + 42), cd + p);
    }
    p += 46 + nl + xl + cl;
  }
  free(dir);
  fclose(f);
  if (!seen)
    debugPrintf("[fix] no Blueprints/db_Leaders.json or db_Characters.json in the APK\n");
  return g_npatch;
}

/* ------------------------------------------------- deflated: by content */
/* The runtime's hook (bionic_zlib.c): inflate() just wrote out[0, n) for
 * strm. Edits are found by their text (unique in the game's data). One that
 * spans two calls is caught when the output continues in the same buffer:
 * the last MAX_FROM - 1 bytes before `out` are looked at again. */
#define STREAMS 8
static struct {
  const void *strm;
  uint8_t *end;
  size_t run;
} g_run[STREAMS];
static int g_run_next;

void port_inflate_out(const void *strm, uint8_t *out, size_t n) {
  if (!g_inflate_on || !n || !enabled())
    return;
  int i = 0;
  while (i < STREAMS && g_run[i].strm != strm)
    i++;
  size_t back = 0;
  if (i < STREAMS && g_run[i].end == out)
    back = g_run[i].run < MAX_FROM - 1 ? g_run[i].run : MAX_FROM - 1;
  if (i == STREAMS) {
    i = g_run_next;
    g_run_next = (g_run_next + 1) % STREAMS;
    g_run[i].strm = strm;
    g_run[i].run = 0;
  } else if (g_run[i].end != out) {
    g_run[i].run = 0;
  }
  g_run[i].end = out + n;
  g_run[i].run += n;

  const char *w = (const char *)out - back;
  size_t wn = n + back;
  for (size_t k = 0; k < N_EDITS; k++) {
    size_t fl = strlen(k_edits[k].from);
    const char *p = w;
    while ((p = find(p, (size_t)(w + wn - p), k_edits[k].from, fl)) != NULL) {
      memcpy((char *)p, k_edits[k].to, fl);
      p += fl;
      static int logged;
      if (logged++ < 8)
        debugPrintf("[fix] inflated data: %s -> %s\n", k_edits[k].from, k_edits[k].to);
    }
  }
}

/* --------------------------------------- loose copies: persistent data */
/* The runtime's hook (bionic_io.c): `real` is about to be opened read-only.
 * For a Blueprints file of ours that needs an edit, the whole edited text
 * (malloc'd, *len bytes) to be read from memory instead; NULL otherwise. */
static void put_mem(size_t off, const Edit *e, void *ctx) { memcpy((char *)ctx + off, e->to, strlen(e->to)); }

void *port_file_replace(const char *real, size_t *len) {
  if (!real)
    return NULL;
  size_t rn = strlen(real);
  int which = target_of(real, rn);
  if (which < 0 || !enabled() || strstr(real, ".apk"))
    return NULL;
  FILE *f = fopen(real, "rb");
  if (!f)
    return NULL;
  fseeko(f, 0, SEEK_END);
  long long n = (long long)ftello(f);
  char *text = n > 0 && n < (8 << 20) ? malloc((size_t)n) : NULL;
  int ok = text && fseeko(f, 0, SEEK_SET) == 0 && fread(text, 1, (size_t)n, f) == (size_t)n;
  fclose(f);
  if (!ok || !locate(k_files[which], text, (size_t)n, put_mem, text)) {
    free(text);
    return NULL;
  }
  debugPrintf("[fix] %s: served with the level 24 fix\n", real);
  *len = (size_t)n;
  return text;
}
