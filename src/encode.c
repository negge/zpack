#include <stdio.h>
#include <stdint.h>
#include "internal.h"

#define MAX_OFFSET (255)
#define BAR_SIZE (60)

typedef struct cost_t cost_t;

struct cost_t {
  uint32_t bits;  /* cost in bits, <= LARGE_COST */
  uint16_t len;   /* block length, <= DATA_MAX */
  uint8_t off;    /* offset, <= MAX_OFFSET - 1 */
  uint8_t next;   /* block_t of the following block (LIT/CPY) */
};

typedef struct entry_t entry_t;

struct entry_t {
  /* Initialized to input data */
  unsigned char byte;

  /* best cost literal pass through, given offset */
  cost_t lit[MAX_OFFSET];

  /* best cost copy from offset, given offset */
  cost_t cpy[MAX_OFFSET];
};

static int elias_cost(int len) {
  int bits = 1;
  while (len >>= 1) bits += 2;
  return bits;
}

#define LIT_COST(len) (1 + 8*(len) + elias_cost(len))
#define CPY_COST(off, len) (1 + 8*(off) + elias_cost(len))

#define EOF_COST (1 + 8)
/* Exceeds the cost of encoding DATA_MAX as single literal */
#define LARGE_COST (8*DATA_MAX + 64)

static void update(cost_t *const c, const int len, const int off,
 const block_t next, const int bits) {
  if (bits < c->bits || (bits == c->bits && len > c->len)) {
    c->bits = bits;
    c->len = len;
    c->off = off;
    c->next = next;
  }
}

static int msb(int v) {
  int ret = 0;
  while (v >>= 1) ret++;
  return ret;
}

static void compute(entry_t *const tbl, const int size, const int flags) {
  int p, o, i;
  int ext = !!(flags & MOD_EXT_CPY);
  /* Incremental match length per offset, updated as p walks backward */
  static int mlen[MAX_OFFSET];
  /* Set initial costs to very large value */
  for (p = 0; p < size; p++) for (o = 0; o < MAX_OFFSET; o++) {
    tbl[p].lit[o].bits = tbl[p].cpy[o].bits = LARGE_COST;
  }
  /* Initialize last node to real EOF costs */
  for (o = 0; o < MAX_OFFSET; o++) {
    tbl[size].lit[o].bits = tbl[size].cpy[o].bits = EOF_COST;
    mlen[o] = 0;
  }

  /* For each position consider cost with both literal and copy blocks */
  for (p = size - 1; p >= 0; p--) {
    static cost_t cbest[MAX_OFFSET];
    static cost_t ubest;

    if (!(flags & MOD_QUIET)) {
      /* Print progress bar */
      o = BAR_SIZE*p/size;
      fprintf(stderr, " [");
      for (i = BAR_SIZE; i > 0; i--) fprintf(stderr, "%c", i > o ? '#' : '.');
      fprintf(stderr, "] %0.2f%%\r", (1 - (float)p/size)*100);
    }

    /* Best copy block given the current offset */
    for (o = 0; o < MAX_OFFSET; o++) cbest[o].bits = LARGE_COST;
    /* Best update block */
    ubest.bits = LARGE_COST;
    /* Consider a copy at each offset whose source byte matches here */
    for (o = 0; o < MAX_OFFSET; o++) {
      int src = p - o - 1; /* MAX_OFFSET is EOF in decoder, so subtract 1 */
      int cm, lo;
      if (src >= 0 && tbl[p].byte == tbl[src].byte) mlen[o]++;
      else { mlen[o] = 0; continue; }
      /* Copy length can be 1 to cm, consider just Elias-gamma brackets */
      cm = mlen[o] - ext;
      for (lo = 1; lo <= cm; lo <<= 1) {
        int top = (lo << 1) - 1;
        int coded = top < cm ? top : cm;
        int len = coded + ext;
        int cont = tbl[p + len].lit[o].bits;
        update(&cbest[o], len, o, LIT, CPY_COST(0, coded) + cont);
        update(&ubest,    len, o, LIT, CPY_COST(1, coded) + cont);
        /* OK to skip literal block if next copy updates offset */
        if (o != tbl[p + len].cpy[o].off) {
          cont = tbl[p + len].cpy[o].bits;
          update(&cbest[o], len, o, CPY, CPY_COST(0, coded) + cont);
          update(&ubest,    len, o, CPY, CPY_COST(1, coded) + cont);
        }
      }
    }
    for (o = 0; o < MAX_OFFSET; o++) {
      /* If both are equal, bias toward the longer length run */
      if (cbest[o].bits < ubest.bits ||
       (cbest[o].bits == ubest.bits && cbest[o].len >= ubest.len))
        tbl[p].cpy[o] = cbest[o];
      else tbl[p].cpy[o] = ubest;
    }
    /* Cost to code literal */
    for (i = 1; i <= size - p; i++) {
      int worst = 0;
      for (o = 0; o < MAX_OFFSET; o++) {
        update(&tbl[p].lit[o], i, o, CPY, LIT_COST(i) + tbl[p + i].cpy[o].bits);
        if (tbl[p].lit[o].bits > worst) worst = tbl[p].lit[o].bits;
      }
      /* Stop when cost to encode next longer literally does not modify DP */
      if (LIT_COST(i + 1) > worst) break;
    }
  }
  if (!(flags & MOD_QUIET)) fprintf(stderr, "\n");

  /* No leading bit on first literal */
  for (o = 0; o < MAX_OFFSET; o++) tbl[0].lit[o].bits--;
}

static int pack(unsigned char *const out, const entry_t *const tbl,
 const int size, const int flags) {
  int b, p, o, m, s, i, bits;

#define write_byte(b) \
  do { \
    out[s++] = b; \
    bits -= 8; \
  } \
  while (0)

#define write_bit(b) \
  do { \
    if (!m) { \
      m = 128; \
      i = s; \
      s++; \
    } \
    if (b) out[i] |= m; \
    m >>= 1; \
    bits--; \
  } \
  while (0)

#define write_length(l) \
  do { \
    int j; \
    j = 1 << msb(l); \
    while (j >>= 1) { \
      write_bit(1); \
      write_bit((l) & j); \
    } \
    write_bit(0); \
  } \
  while (0)

#define ZPACK_CHECK_BITS(b) \
 ZPACK_ERROR(bits != b, ("Expected %i bits, found %i", b, bits))

  b = LIT;
  p = o = m = s = i = 0;
  bits = tbl[p].lit[o].bits;
  while (p < size) {
    const cost_t *c = b == CPY ? &tbl[p].cpy[o] : &tbl[p].lit[o];
    ZPACK_CHECK_BITS(c->bits);
    /* Emit literal block */
    if (b == LIT) {
      /* First block is always a literal with implicit leading 0 */
      if (p > 0) write_bit(0);
      write_length(c->len);
      for (b = 0; b < c->len; b++) write_byte(tbl[p + b].byte);
    }
    /* Emit copy block */
    else {
      if (o == c->off) write_bit(0);
      else {
        write_bit(1);
        write_byte(MAX_OFFSET - (c->off + 1));
      }
      write_length(c->len - !!(flags & MOD_EXT_CPY));
    }
    p += c->len;
    o = c->off;
    b = c->next;
  }
  ZPACK_CHECK_BITS(EOF_COST);
  /* Write EOF flag */
  write_bit(1);
  write_byte(MAX_OFFSET);
  return s;
}

int compress(unsigned char *const out, const unsigned char *const in,
 const int size, const int flags) {
  entry_t *tbl = calloc(size + 1, sizeof(entry_t));
  int p, ret;
  ZPACK_ERROR(!tbl, ("Out of memory allocating %i table entries", size + 1));
  for (p = 0; p < size; p++) tbl[p].byte = in[p];
  compute(tbl, size, flags);
  ret = pack(out, tbl, size, flags);
  free(tbl);
  return ret;
}
