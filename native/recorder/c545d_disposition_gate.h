/* Next-recorder candidate: post-seal media disposition, no I/O.
 * Serialized caller supplies independent evidence from the same closed file.
 * This is NOT a publication, retry, rename or deletion authorization.
 * Incomplete files must also be retained, not treated as normal recordings.
 * No modification to epoch/fragment/session gate behavior. */
#ifndef C545D_DISPOSITION_GATE_H
#define C545D_DISPOSITION_GATE_H
#include "c545d_fragment_gate.h"

typedef enum {
    C545D_RETAIN_UNQUALIFIED = 0,
    C545D_RETAIN_NORMAL_CANDIDATE,
    C545D_RETAIN_FAULT_PARTIAL_CANDIDATE
} C545dMediaDisposition;

typedef struct {
    uint64_t generation, fragment_id;
    /* Independent file identity and immutable hash verification, and
       successful independent decoding of all PRESENT media. */
    bool identity_verified, bytes_verified, decoded_present_media;
    bool admitted_identity_coverage, interval_evidence_valid;
    /* The caller must associate the fault with THIS fragment. Do not
       infer it merely from a fault in the same epoch. Operator stop can
       override the epoch reason, so retain the observed fault separately. */
    bool fault_associated;
    bool video_present, audio_present, observed_partial_coverage;
    uint64_t admitted_audio_intersections;
    /* The existing normal strict gate, without any new tolerance. */
    bool strict_normal_pass;
} C545dMediaEvidence;

static inline C545dMediaDisposition c545d_media_disposition(
        const C545dEpochGate *epoch, const C545dFragmentGate *fragments,
        const C545dMediaEvidence *m) {
    if (!epoch || !fragments || !m || epoch->phase != C545D_E_SEALED ||
        !epoch->output_eos || epoch->eos_mask != C545D_EPOCH_ALL ||
        !c545d_fragment_complete(fragments, epoch) ||
        m->generation != epoch->generation ||
        m->fragment_id >= epoch->closed_fragments ||
        !m->identity_verified || !m->bytes_verified ||
        !m->decoded_present_media || !m->admitted_identity_coverage ||
        !m->interval_evidence_valid || !m->video_present)
        return C545D_RETAIN_UNQUALIFIED;
    if (!m->audio_present &&
        (m->admitted_audio_intersections != 0 || !m->observed_partial_coverage))
        return C545D_RETAIN_UNQUALIFIED;
    if (m->strict_normal_pass) {
        if (!m->audio_present || m->observed_partial_coverage)
            return C545D_RETAIN_UNQUALIFIED;
        return C545D_RETAIN_NORMAL_CANDIDATE;
    }
    /* The qualified audio recovery reasons were added after the original
     * fault range. They also permit RETENTION ONLY when the same independent
     * fragment evidence is complete. Mux refusal and unknown reasons do not. */
    if (m->fault_associated && m->observed_partial_coverage &&
        ((epoch->reason >= C545D_E_TRANSPORT && epoch->reason <= C545D_E_OPERATOR) ||
         epoch->reason == C545D_E_AUDIO_SOURCE_LOSS ||
         epoch->reason == C545D_E_AUDIO_OWNERSHIP_LOSS))
        return C545D_RETAIN_FAULT_PARTIAL_CANDIDATE;
    return C545D_RETAIN_UNQUALIFIED;
}
#endif
