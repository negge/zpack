#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "io.h"
#include "stubs.h"

#define PROG_ORG (1)

const char *OPTSTRING = "o:O:cpDxbqh";

const struct option OPTIONS[] = {
  { "output",   required_argument, NULL, 'o' },
  { "origin",   required_argument, NULL, 'O' },
  { "check",    no_argument,       NULL, 'c' },
  { "payload",  no_argument,       NULL, 'p' },
  { "decode",   no_argument,       NULL, 'D' },
  { "ext-copy", no_argument,       NULL, 'x' },
  { "bits",     no_argument,       NULL, 'b' },
  { "quiet",    no_argument,       NULL, 'q' },
  { "help",     no_argument,       NULL, 'h' },
  { NULL,       0,                 NULL,  0  }
};

static void usage(const char *argv0) {
  fprintf(stderr, "Usage: %s [options] <binary>\n\n"
   "Options: \n\n"
   "  -o --output <program>           Output file name for packed program\n"
   "  -O --origin <address>           Program base address (default 0x1100)\n"
   "  -c --check                      Compress stdin and print statistics\n"
   "  -p --payload                    Write out just the payload\n"
   "  -D --decode                     Assume packed input and decompress\n"
   "  -x --ext-copy                   Extend copy length by 1 (min of 2)\n"
   "  -b --bits                       Write per-block cost map to <output>.bits\n"
   "  -q --quiet                      Print only error messages\n"
   "  -h --help                       Display this help and exit\n",
   argv0);
}

/* Identify stub used in packed binary */
static const zpack_stub *check_stub(const unsigned char *const in, short org) {
  int i;
  for (i = 0; i < sizeof(ZPACK_STUBS)/sizeof(zpack_stub); i++) {
    const zpack_stub *stub = &ZPACK_STUBS[i];
    /* Set the origin */
    *(short *)&stub->buf[PROG_ORG] = org;
    if (!memcmp(in, stub->buf, stub->size)) return stub;
  }
  return NULL;
}

/* Find stub based on configuration flags */
static const zpack_stub *find_stub(const int flags) {
  char tmp[32];
  int i;
  sprintf(tmp, "stub");
  if (flags & MOD_EXT_CPY) sprintf(tmp + strlen(tmp), "x");
  for (i = 0; i < sizeof(ZPACK_STUBS)/sizeof(zpack_stub); i++) {
    const zpack_stub *stub = &ZPACK_STUBS[i];
    if (strcmp(stub->name, tmp) == 0) return stub;
  }
  ZPACK_ERROR(1, ("Could not find stub '%s'", tmp));
}

static int digits(int v) {
  int ret = 1;
  while (v/=10) ret++;
  return ret;
}

static void print_stats(const zpack_stats *const stats, int flags,
 const zpack_stub *const stub) {
  fprintf(stderr, "Encoded size: %i bits\n", stats->bits);
  fprintf(stderr, "Packed ratio: %i/%i (%0.2f%%)\n", stats->packed, stats->size,
   100.0f*stats->packed/stats->size);

  /* Size columns based on total values */
  char fmt[] = "%9s: %3i, %4i bits%s\n";
  fmt[6] = digits(stats->blocks) + '0';
  fmt[11] = digits(stats->bits) + '0';

#define MAX(a, b) ((a) > (b) ? (a) : (b))

  char fmt2[] = ", decodes %0i bytes (%0.2f%%)";
  fmt2[11] = MAX(fmt2[11], digits(stats->hist[LIT].bytes) + '0');
  fmt2[11] = MAX(fmt2[11], digits(stats->hist[CPY].bytes) + '0');
  fmt2[11] = MAX(fmt2[11], digits(stats->hist[UPD].bytes) + '0');

#define print_stat(l, h) \
  do { \
    char buf[80] = ""; \
    if (h.bytes) sprintf(buf, fmt2, h.bytes, 100.0f*h.bits/(h.bytes*8)); \
    fprintf(stderr, fmt, l, h.cnt, h.bits, buf); \
  } \
  while (0)

  print_stat("Literal", stats->hist[LIT]);
  print_stat("Update", stats->hist[UPD]);
  print_stat("Copy", stats->hist[CPY]);
  fprintf(stderr, fmt, "EOF", 1, 9, "");
  fprintf(stderr, fmt, "Total", stats->blocks, stats->bits, "");

  if (flags & MOD_PAYLOAD) {
    fprintf(stderr, "Decoded size: %i bytes\n", stats->size);
  }
  else {
    fprintf(stderr, "Decoder stub: %i bytes, %s.com\n", stub->size, stub->name);
    int size = stats->packed + stub->size;
    fprintf(stderr, "Binary ratio: %i/%i (%0.2f%%)\n", size, stats->size,
     100.f*size/stats->size);
  }
}

int main(int argc, char *argv[]) {
  int c;
  int opt_index;
  char *output;
  char *input;
  static unsigned char in[DATA_MAX];
  int size;
  short origin;
  int flags;
  const zpack_stub *stub = NULL;
  /* Incompressible data will be slightly larger than input */
  static unsigned char out[DATA_MAX + 8];
  zpack_stats stats;
  FILE *bits = NULL;
  /* Parse the parameters */
  output = NULL;
  input = NULL;
  origin = 0x1100;
  flags = 0;
  while ((c = getopt_long(argc, argv, OPTSTRING, OPTIONS, &opt_index)) != EOF) {
    switch (c) {
      case 'o' : {
        output = optarg;
        break;
      }
      case 'O' : {
        origin = strtol(optarg, NULL, 0);
        break;
      }
      case 'c' : {
        input = "-";
        break;
      }
      case 'p' : {
        flags |= MOD_PAYLOAD;
        break;
      }
      case 'D' : {
        flags |= MOD_DECODE;
        break;
      }
      case 'x' : {
        flags |= MOD_EXT_CPY;
        break;
      }
      case 'b' : {
        flags |= MOD_BITS;
        break;
      }
      case 'q' : {
        flags |= MOD_QUIET;
        break;
      }
      case 'h' :
      default : {
        usage(argv[0]);
        return EXIT_FAILURE;
      }
    }
  }
  if (argc - optind > 1) {
    fprintf(stderr, "More than one <binary> specified!\n\n");
    usage(argv[0]);
    return EXIT_FAILURE;
  }
  if (input == NULL && output == NULL && !(flags & MOD_BITS)) {
    fprintf(stderr, "Output -o <program> is required!\n\n");
    usage(argv[0]);
    return EXIT_FAILURE;
  }
  if (input == NULL && optind == argc) {
    fprintf(stderr, "No <binary> specified!\n\n");
    usage(argv[0]);
    return EXIT_FAILURE;
  }
  if (input != NULL && optind != argc) {
    fprintf(stderr, "Do not provide <binary> with -c --check!\n\n");
    usage(argv[0]);
    return EXIT_FAILURE;
  }
  if (optind != argc) {
    input = argv[optind];
  }
  /* Load the data */
  size = load(input, in, DATA_MAX);

  /* --bits: open <output>.bits (or stdout when no -o) for the cost map */
  if (flags & MOD_BITS) {
    if (output != NULL) {
      static char name[1024];
      char *dot;
      strcpy(name, output);
      dot = strrchr(name, '.');
      if (dot != NULL && strchr(dot, '/') == NULL) *dot = '\0';
      strcat(name, ".bits");
      bits = fopen(name, "w");
      ZPACK_ERROR(bits == NULL, ("Unable to open bits file '%s'", name));
    }
    else bits = stdout;
  }

  if (flags & MOD_DECODE) {
    if (flags & MOD_PAYLOAD) decompress(out, in, size, &stats, flags, bits);
    else {
      /* Read the origin */
      origin = *(short *)&in[PROG_ORG];
      stub = check_stub(in, origin);
      ZPACK_ERROR(!stub, ("File '%s' not compressed with zpack", input));
      /* Print origin */
      fprintf(stderr, "Program org: 0x%x\n", origin);
      /* Skip over stub */
      decompress(out, in + stub->size, size - stub->size, &stats, flags, bits);
    }
  }
  else {
    static unsigned char dec[DATA_MAX];
    decompress(dec, out, compress(out, in, size, flags), &stats, flags, bits);

    /* Test decoded payload matches input */
    ZPACK_ERROR(size != stats.size,
     ("Decoded size %i does not match input size %i", stats.size, size));
    ZPACK_ERROR(memcmp(in, dec, size), ("Decoded output does not match input"));

    /* Fixup the program origin */
    stub = find_stub(flags);
    *(short *)&stub->buf[PROG_ORG] = origin;
  }

  /* Print statistics */
  if (!(flags & MOD_QUIET)) print_stats(&stats, flags, stub);

  if (output != NULL) {
    /* Write decoded payload */
    if (flags & MOD_DECODE) store(output, out, stats.size);
    /* Write encoded binary */
    else {
      static unsigned char buf[DATA_MAX];
      int len = 0;

#define write_buf(b, l) \
  do { \
    memcpy(&buf[len], b, l); \
    len += l; \
  } \
  while (0)

      /* Write the decoder stub if not -p --payload */
      if (!(flags & MOD_PAYLOAD)) write_buf(stub->buf, stub->size);
      /* Write the payload */
      write_buf(out, stats.packed);

      store(output, buf, len);
    }
  }
  if (bits != NULL && bits != stdout) fclose(bits);
  return EXIT_SUCCESS;
}
