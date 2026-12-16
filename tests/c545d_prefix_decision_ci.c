#include "c545d_prefix_decision_ci.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    C545dPrefixKey p={0,40,640}, c={40,40,640}, unknown={20,40,640};
    C545dPrefixState s;
    unsigned n=0;
    for (unsigned arrived=0; arrived<2; arrived++)
    for (unsigned commit=0; commit<2; commit++)
    for (unsigned prior=0; prior<2; prior++) {
        assert(prefix_state_init(&s,p,c));
        if (prior) assert(prefix_state_visit(&s,p)==PREFIX_PRIOR);
        if (arrived) assert(prefix_state_visit(&s,c)==PREFIX_CANDIDATE);
        if (commit) assert(prefix_state_commit(&s)); else prefix_state_reject(&s);
        if (!arrived) assert(prefix_state_visit(&s,c)==PREFIX_CANDIDATE);
        assert(prefix_state_release(&s)==(bool)commit);
        assert(prefix_state_drained(&s,true));
        prefix_state_reject(&s); /* later stop cannot undo commit */
        assert(prefix_state_drained(&s,true)); n++;
    }
    assert(prefix_state_init(&s,p,c)); prefix_state_reject(&s);
    assert(prefix_state_visit(&s,p)==PREFIX_PRIOR && prefix_state_drained(&s,false)); n++;
    assert(prefix_state_init(&s,p,c)); assert(prefix_state_visit(&s,unknown)==PREFIX_UNKNOWN);
    assert(!prefix_state_commit(&s)&&!prefix_state_drained(&s,false)); n++;
    assert(prefix_state_init(&s,p,c)); assert(prefix_state_visit(&s,p)==PREFIX_PRIOR);
    assert(prefix_state_visit(&s,p)==PREFIX_UNKNOWN&&!prefix_state_commit(&s)); n++;
    assert(prefix_state_init(&s,p,c)); assert(prefix_state_commit(&s));
    assert(!prefix_state_drained(&s,true)); n++;
    assert(!prefix_state_init(&s,c,p)); n++;
    printf("prefix_state cases=%u PASS\n",n); return 0;
}
