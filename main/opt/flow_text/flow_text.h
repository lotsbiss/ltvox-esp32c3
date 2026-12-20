#pragma once
#include "live8.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Supply 1..capacity raw bytes, 0 at the true end of input, or a negative
 * value on transport failure. UTF-8 sequences may be split across reads.
 * Wait for actual data rather than reporting an empty read on a timeout. */
typedef int (*Ch8Read)(void *context, char *dst, size_t capacity);
enum { CH8_READ_ERROR = -7 };
/* Same style, arena, callback and status semantics as ch8_say_utf8().
 * The read callback can lead stats.consumed by up to 572 bytes. The source
 * and sink must not reuse the arena while a synthesis call is active.
 * A transport error returns CH8_READ_ERROR. Earlier PCM can already have
 * been delivered, just as with a later invalid text span. */
int ch8_say_source(const Ch8Voice *voice, Ch8Read read, void *context, int style,
                   void *scratch, size_t bytes, Ch8PcmSink output, void *user,
                   Ch8Utterance *stats);

#ifdef __cplusplus
}
#endif
