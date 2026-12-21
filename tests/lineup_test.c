#include <stddef.h>
#include <stdint.h>

/* Minimal freestanding allocator + string ops for deterministic wasm32 testing. */
static unsigned char heap[8 * 1024 * 1024];
static size_t heapTop = 0;

typedef struct {
  size_t size;
  size_t pad;
} AllocHdr;

void *memset(void *dst, int c, size_t n) {
  unsigned char *p = (unsigned char *)dst;
  while (n--) *p++ = (unsigned char)c;
  return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
  unsigned char *d = (unsigned char *)dst;
  const unsigned char *s = (const unsigned char *)src;
  while (n--) *d++ = *s++;
  return dst;
}

size_t strlen(const char *s) {
  size_t n = 0;
  while (s && s[n]) n++;
  return n;
}

char *strncpy(char *dst, const char *src, size_t n) {
  size_t i = 0;
  for (; i < n && src && src[i]; i++) dst[i] = src[i];
  for (; i < n; i++) dst[i] = '\0';
  return dst;
}

static int streq(const char *a, const char *b) {
  size_t i = 0;
  while (a[i] && b[i]) {
    if (a[i] != b[i]) return 0;
    i++;
  }
  return a[i] == b[i];
}

void *malloc(size_t n) {
  if (n == 0) n = 1;
  size_t align = (n + 15u) & ~15u;
  if (heapTop + sizeof(AllocHdr) + align > sizeof(heap)) return NULL;
  AllocHdr *h = (AllocHdr *)(heap + heapTop);
  h->size = align;
  h->pad = 0;
  heapTop += sizeof(AllocHdr) + align;
  return (void *)(h + 1);
}

void *calloc(size_t nmemb, size_t size) {
  size_t total = nmemb * size;
  void *p = malloc(total);
  if (p) memset(p, 0, total);
  return p;
}

void free(void *p) { (void)p; }

void *realloc(void *p, size_t n) {
  if (!p) return malloc(n);
  AllocHdr *h = ((AllocHdr *)p) - 1;
  if (n <= h->size) return p;
  void *np = malloc(n);
  if (!np) return NULL;
  memcpy(np, p, h->size);
  return np;
}

#include "core/lineup.h"

static void fmt_u(char *dst, const char *prefix, int v) {
  char rev[16];
  int k = 0;
  if (v == 0) rev[k++] = '0';
  while (v > 0) { rev[k++] = (char)('0' + (v % 10)); v /= 10; }
  size_t i = 0;
  while (prefix[i]) { dst[i] = prefix[i]; i++; }
  while (k > 0) dst[i++] = rev[--k];
  dst[i] = '\0';
}

static int check(int cond, int code) { return cond ? 0 : code; }

static OtvItem srcItems[3200];
static int filterIdx[3200];
static OtvItem outItem;

int run_lineup_tests(void) {
  LiveLineup l;
  memset(&l, 0, sizeof l);
  int r = 0;

  /* Populate 3200 unique channels; channel 1500 gets 6 backup streams */
  for (int i = 0; i < 3200; i++) {
    memset(&srcItems[i], 0, sizeof(OtvItem));
    fmt_u(srcItems[i].title, "CH-", i + 1);
    fmt_u(srcItems[i].category, "CAT-", i % 5);
    fmt_u(srcItems[i].streamUrl, "http://example.invalid/live/", i + 1);
    srcItems[i].streamId = 10000 + i;
    srcItems[i].isXtream = 1;
    if (i == 511 || i == 513 || i == 1500) {
      srcItems[i].nstreams = 6;
      srcItems[i].activeStreamIdx = 3;
      for (int s = 0; s < 6; s++) {
        fmt_u(srcItems[i].streams[s].url, "http://example.invalid/b/", i * 10 + s);
        fmt_u(srcItems[i].streams[s].quality, "Q-", s);
        fmt_u(srcItems[i].streams[s].feed, "F-", s);
      }
    }
  }

  /* 1. Exact position preservation at 511, 513, 1500, and 3000 (no 512 cap!) */
  const int counts[] = { 512, 514, 1501, 3000 };
  const int targets[] = { 511, 513, 1500, 2999 };
  for (int t = 0; t < 4; t++) {
    int n = counts[t];
    int target = targets[t];
    if ((r = check(lineup_build(&l, srcItems, NULL, n, target) == 1, 10 + t))) return r;
    if ((r = check(l.count == n, 20 + t))) return r;
    if ((r = check(l.pos == target, 30 + t))) return r;
    if ((r = check(lineup_load_item(&l, l.pos, &outItem) == 1, 40 + t))) return r;
    char expTitle[64];
    fmt_u(expTitle, "CH-", target + 1);
    if ((r = check(streq(outItem.title, expTitle), 50 + t))) return r;
    lineup_clear(&l);
    heapTop = 0;
  }

  /* 2. Full 3200-channel wraparound & rapid zapping across boundaries */
  if ((r = check(lineup_build(&l, srcItems, NULL, 3200, 0) == 1, 60))) return r;
  if ((r = check(lineup_wrap(0, l.count, -1) == 3199, 61))) return r;
  if ((r = check(lineup_wrap(3199, l.count, 1) == 0, 62))) return r;
  if ((r = check(lineup_wrap(511, l.count, 1) == 512, 63))) return r;
  if ((r = check(lineup_wrap(512, l.count, 1) == 513, 64))) return r;
  if ((r = check(lineup_wrap(1500, l.count, -2000) == 2700, 65))) return r;

  /* Rapid zapping simulation: +1 1000 times from 1000 lands on 2000, -1 2005 times lands on 3195 */
  int z = 1000;
  for (int i = 0; i < 1000; i++) z = lineup_wrap(z, l.count, 1);
  if ((r = check(z == 2000, 66))) return r;
  for (int i = 0; i < 2005; i++) z = lineup_wrap(z, l.count, -1);
  if ((r = check(z == 3195, 67))) return r;

  /* 3. Verify backup streams at position 1500 preserved intact */
  if ((r = check(lineup_load_item(&l, 1500, &outItem) == 1, 70))) return r;
  if ((r = check(outItem.nstreams == 6 && outItem.activeStreamIdx == 3, 71))) return r;
  if ((r = check(streq(outItem.streams[5].url, "http://example.invalid/b/15005"), 72))) return r;
  if ((r = check(streq(outItem.streams[3].quality, "Q-3"), 73))) return r;
  if ((r = check(streq(outItem.streams[0].feed, "F-0"), 74))) return r;

  /* 4. Direct number entry bounds */
  if ((r = check(lineup_parse_number(l.count, 0) == -1, 80))) return r;
  if ((r = check(lineup_parse_number(l.count, -5) == -1, 81))) return r;
  if ((r = check(lineup_parse_number(l.count, 3201) == -1, 82))) return r;
  if ((r = check(lineup_parse_number(l.count, 1) == 0, 83))) return r;
  if ((r = check(lineup_parse_number(l.count, 512) == 511, 84))) return r;
  if ((r = check(lineup_parse_number(l.count, 514) == 513, 85))) return r;
  if ((r = check(lineup_parse_number(l.count, 1501) == 1500, 86))) return r;
  if ((r = check(lineup_parse_number(l.count, 3200) == 3199, 87))) return r;

  /* 5. Memory efficiency: packed arena + entries must be < 10% of 3200 * sizeof(OtvItem) */
  size_t packedBytes = (size_t)l.count * sizeof(LineupEntry) +
                       (size_t)l.streamCount * sizeof(LineupStream) +
                       l.arenaLen;
  size_t fullBytes = (size_t)l.count * sizeof(OtvItem);
  if ((r = check(packedBytes * 10 < fullBytes, 90))) return r;

  /* 6. Category change / filtered subset boundaries (every 2nd channel -> 1600 items) */
  int fn = 0;
  for (int i = 0; i < 3200; i++) {
    if ((i % 2) == 1) filterIdx[fn++] = i;
  }
  if ((r = check(fn == 1600, 95))) return r;
  if ((r = check(lineup_build(&l, srcItems, filterIdx, fn, 750) == 1, 96))) return r;
  if ((r = check(l.count == 1600 && l.pos == 750, 97))) return r;
  /* filterIdx[750] == 1501 -> CH-1502 */
  if ((r = check(lineup_load_item(&l, 750, &outItem) == 1, 98))) return r;
  if ((r = check(streq(outItem.title, "CH-1502"), 99))) return r;
  /* Filter boundary wrap: 1599 -> 0 (CH-2), 0 -> 1599 (CH-3200) */
  if ((r = check(lineup_load_item(&l, lineup_wrap(1599, l.count, 1), &outItem) == 1 && streq(outItem.title, "CH-2"), 100))) return r;
  if ((r = check(lineup_load_item(&l, lineup_wrap(0, l.count, -1), &outItem) == 1 && streq(outItem.title, "CH-3200"), 101))) return r;

  /* 7. Out-of-range / empty safety */
  if ((r = check(lineup_build(&l, srcItems, NULL, 0, 0) == 0 && l.count == 0, 110))) return r;
  if ((r = check(lineup_load_item(&l, 0, &outItem) == 0, 111))) return r;
  if ((r = check(lineup_parse_number(0, 1) == -1, 112))) return r;

  lineup_clear(&l);
  return 0;
}
