/* Serialized, experimental output-bus gate. The caller owns live source
 * references and supplies values parsed from the actual message (not names).
 * No GStreamer or file ownership; no permission to publish or restart. */
#ifndef C545D_BUS_GATE_H
#define C545D_BUS_GATE_H
#include "c545d_fragment_gate.h"
typedef enum { C545D_BUS_OTHER, C545D_BUS_OPEN, C545D_BUS_CLOSE,
               C545D_BUS_EOS, C545D_BUS_ERROR } C545dBusKind;
typedef struct {
    C545dFragmentGate fragments;
    const void *pipeline, *mux;
} C545dBusGate;
/* Fresh zeroed adapter per graph; the old graph must be quiescent before
 * destroying its adapter or reusing pointers. Drain the owned output bus. */
static inline bool c545d_bus_bind_width(C545dBusGate *b, const C545dEpochGate *e,
        const void *pipeline, const void *mux, const char *prefix, unsigned digits) {
    if (!b || !pipeline || !mux || pipeline == mux || b->pipeline || b->mux) return false;
    if (!c545d_fragment_begin_width(&b->fragments,e,prefix,digits)) return false;
    b->pipeline=pipeline; b->mux=mux; return true;
}
static inline bool c545d_bus_bind(C545dBusGate *b, const C545dEpochGate *e,
        const void *pipeline, const void *mux, const char *prefix) {
    return c545d_bus_bind_width(b,e,pipeline,mux,prefix,10u);
}
/* Call on every relevant message on the owned bus. Invalid generation,
 * source, fields, order or output error fail closed. The caller stops on
 * false, preserves files for inspection, and never auto-recovers this gate. */
static inline bool c545d_bus_event(C545dBusGate *b, C545dEpochGate *e,
        uint64_t gen, const void *source, C545dBusKind kind, uint64_t id,
        const char *location, uint64_t running_ns) {
    bool ok=false;
    if (!e) return false;
    if (!b || !b->pipeline || !b->mux || gen != e->generation ||
        gen != b->fragments.generation || e->phase >= C545D_E_SEALED) goto bad;
    switch (kind) {
    case C545D_BUS_OTHER: return true;
    case C545D_BUS_OPEN: case C545D_BUS_CLOSE:
        ok=source==b->mux && c545d_fragment_event(&b->fragments,e,gen,id,
                location,running_ns,kind==C545D_BUS_OPEN); break;
    case C545D_BUS_EOS:
        ok=source==b->pipeline && c545d_fragment_complete(&b->fragments,e) &&
            c545d_epoch_output_eos(e,gen); break;
    case C545D_BUS_ERROR: default: break;
    }
    if (ok) return true;
bad:
    c545d_epoch_fail(e); return false;
}
#endif
