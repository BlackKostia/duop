/* Freestanding harness for src/fs/lzma_alone.c: the record protocol of inflate_stream_cli.c. flags 0: lzma_alone_decode (a .lzma file, max_out = the cap);
 * flags 1: lzma_zip_decode (zip method 14: max_out = the size the zip entry states). */
#include "duop_xz.h"
#define CLI_DECODE(stream, len, flags, max_out, sink, res) ((flags) == 1 ? lzma_zip_decode(stream, len, max_out, sink, res) : lzma_alone_decode(stream, len, max_out, sink, res))
#include "inflate_stream_cli.c"
