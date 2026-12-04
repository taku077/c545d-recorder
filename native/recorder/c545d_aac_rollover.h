/* Bounded AAC-LC rollover ownership candidate. Serialized output-side caller
 * supplies verified generation, configuration identity and a common 48k sample
 * coordinate. Only complete 1024-sample access units are supported. No I/O,
 * timestamp edits, graph control, or file publication. NOT wired to muxers.
 * begin is called at actual new-file boundary, before its first admitted AU;
 * commit only after successful acceptance of an ORIGINAL AU, never preroll.
 * Any failed contract poisons this generation: retain original bytes and
 * fail closed; never treat failure as authority to drop or synthesize media. */
#ifndef C545D_AAC_ROLLOVER_H
#define C545D_AAC_ROLLOVER_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define C545D_AAC_AU_SAMPLES UINT64_C(1024)
#define C545D_AAC_MAX_BYTES 8192u

typedef enum {
    C545D_AAC_REFUSED = 0, C545D_AAC_FIRST, C545D_AAC_PREROLL
} C545dAacBegin;
typedef struct {
    uint64_t generation, config, fragment, next_sample, count, offset;
    size_t last_size;
    unsigned char last[C545D_AAC_MAX_BYTES];
    bool initialized, active, closed, failed, preroll;
} C545dAacRollover;
typedef struct {
    uint64_t generation, fragment, preceding_sample, first_sample;
    size_t bytes;
    unsigned char data[C545D_AAC_MAX_BYTES];
} C545dAacPrefix;
typedef struct {
    uint32_t empty_duration, media_duration, track_duration, media_start;
    int16_t roll_distance;
} C545dAacEdits;

static inline void c545d_aac_invalidate(C545dAacRollover *s) {
    if (s) {
        memset(s->last, 0, sizeof s->last);
        s->last_size = 0; s->failed = true; s->active = false;
        s->closed = false; s->preroll = false;
    }
}

/* Reset only with a fresh, strictly newer epoch and exact verified AAC-LC
 * format/config identity (caller contract, not an AAC bitstream parser). */
static inline bool c545d_aac_epoch(C545dAacRollover *s,
        uint64_t generation, uint64_t config) {
    if (!s || !generation || !config ||
        (s->initialized && (s->active || generation <= s->generation))) return false;
    memset(s, 0, sizeof *s);
    s->generation = generation; s->config = config; s->initialized = true;
    return true;
}

/* Positive offset relative to first presented video sample, including zero.
 * The reference coordinate must be independently established by the adapter.
 * A gap/overlap or unexpected boundary is refused, never "corrected". */
static inline C545dAacBegin c545d_aac_begin(C545dAacRollover *s,
        uint64_t generation, uint64_t config, uint64_t fragment,
        uint64_t video_sample, uint64_t first_sample, C545dAacPrefix *out) {
    if (out) memset(out, 0, sizeof *out);
    if (!s || !out || !s->initialized || s->failed || s->active ||
        generation != s->generation || config != s->config ||
        first_sample < video_sample || first_sample - video_sample > C545D_AAC_AU_SAMPLES ||
        first_sample > UINT64_MAX-C545D_AAC_AU_SAMPLES) goto refuse;
    if (s->closed) {
        if (s->fragment == UINT64_MAX || fragment != s->fragment+1 ||
            !s->last_size || first_sample != s->next_sample ||
            first_sample < C545D_AAC_AU_SAMPLES) goto refuse;
        out->generation = generation; out->fragment = fragment;
        out->first_sample = first_sample;
        out->preceding_sample = first_sample-C545D_AAC_AU_SAMPLES;
        out->bytes = s->last_size;
        memcpy(out->data, s->last, out->bytes);
        s->preroll = true;
    } else {
        if (fragment || s->last_size) goto refuse;
        s->preroll = false;
    }
    s->offset = first_sample-video_sample;
    s->fragment = fragment; s->next_sample = first_sample;
    s->count = 0; s->active = true; s->closed = false;
    /* Consumed previous AU; do not allow it to survive an empty fragment. */
    memset(s->last, 0, sizeof s->last);
    s->last_size = 0;
    return s->preroll ? C545D_AAC_PREROLL : C545D_AAC_FIRST;
refuse:
    c545d_aac_invalidate(s);
    return C545D_AAC_REFUSED;
}

static inline bool c545d_aac_commit(C545dAacRollover *s,
        uint64_t generation, uint64_t config, uint64_t fragment,
        uint64_t sample, uint64_t duration_samples, const void *data, size_t bytes) {
    if (!s || !s->initialized || !s->active || s->failed ||
        generation != s->generation || config != s->config ||
        fragment != s->fragment || sample != s->next_sample ||
        duration_samples != C545D_AAC_AU_SAMPLES || !data || !bytes ||
        bytes > sizeof s->last || sample > UINT64_MAX-duration_samples ||
        s->count == UINT64_MAX) {
        c545d_aac_invalidate(s); return false;
    }
    memset(s->last, 0, sizeof s->last);
    memcpy(s->last, data, bytes);
    s->last_size = bytes; s->next_sample = sample+duration_samples;
    ++s->count;
    return true;
}

/* Produce exact edit values BEFORE finalization, after all admitted original
 * AAC AUs are accepted. Full-frame duration only; partial final AU, overflow,
 * non-integral movie timescale or missing EOS accounting need another path.
 * No rounding and no automatic change to the existing recording. */
static inline bool c545d_aac_edits(const C545dAacRollover *s,
        uint32_t movie_scale, C545dAacEdits *out) {
    uint64_t samples, ticks, gap;
    if (out) memset(out, 0, sizeof *out);
    if (!s || !out || !s->active || s->failed || !s->preroll ||
        !s->count || !movie_scale || s->count > UINT64_MAX/C545D_AAC_AU_SAMPLES) return false;
    samples = s->count*C545D_AAC_AU_SAMPLES;
    if (samples > UINT64_MAX/movie_scale || s->offset > UINT64_MAX/movie_scale) return false;
    ticks = samples*movie_scale; gap = s->offset*movie_scale;
    if (ticks%48000u || gap%48000u) return false;
    ticks /= 48000u; gap /= 48000u;
    if (ticks > UINT32_MAX || gap > UINT32_MAX || ticks+gap > UINT32_MAX) return false;
    out->empty_duration = (uint32_t)gap;
    out->media_duration = (uint32_t)ticks;
    out->track_duration = (uint32_t)(ticks+gap);
    out->media_start = 1024u; out->roll_distance = -1;
    return true;
}

/* Only normal, successfully finalized predecessor eligible for next file.
 * Caller MUST invalidate on stop, fault, flush, discontinuity, caps change,
 * or unqualified close. Caller supplies actual boundary/close evidence. */
static inline bool c545d_aac_close(C545dAacRollover *s,
        uint64_t generation, uint64_t fragment, bool normal_closed) {
    if (!s || !s->active || s->failed || generation != s->generation ||
        fragment != s->fragment || !normal_closed || !s->count || !s->last_size) {
        c545d_aac_invalidate(s); return false;
    }
    s->active = false; s->closed = true;
    return true;
}
#endif
