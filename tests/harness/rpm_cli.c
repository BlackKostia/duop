/* Freestanding harness for src/fs/arc_rpm.c + arc_unwrap.c: the record protocol of inflate_stream_cli.c. flags 0: arc_rpm_decode (an rpm file); flags 1: arc_unwrap_decode (a
 * compressed or plain cpio). */
#define CLI_GUARD 1
#include "duop_arcparse.h"
#include "duop_pal.h"
#define CLI_DECODE(stream, len, flags, max_out, sink, res) ((flags) == 1 ? arc_unwrap_decode(stream, len, max_out, sink, res) : arc_rpm_decode(stream, len, max_out, sink, res))
#include "inflate_stream_cli.c"
