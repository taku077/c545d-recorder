/* Direct controls for bounded candidate; no GStreamer or recording I/O. */
#include "../native/recorder/c545d_aac_rollover.h"
#include <stdio.h>
#include <stdlib.h>
static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr,"check %u line %d\n",checks,__LINE__); exit(1); } } while (0)
static const unsigned char a[]={1,2,3,4}, b[]={5,6,7,8,9};
static void first(C545dAacRollover *s, C545dAacPrefix *p) {
    memset(s,0,sizeof *s);
    CHECK(c545d_aac_epoch(s,1,42));
    CHECK(c545d_aac_begin(s,1,42,0,0,0,p)==C545D_AAC_FIRST);
    CHECK(!p->bytes);
    CHECK(c545d_aac_commit(s,1,42,0,0,1024,a,sizeof a));
    CHECK(c545d_aac_commit(s,1,42,0,1024,1024,b,sizeof b));
    CHECK(c545d_aac_close(s,1,0,true));
}
int main(void) {
    C545dAacRollover s;
    C545dAacPrefix p;
    C545dAacEdits e;
    unsigned i,j;
    const uint32_t scales[]={3000,48000};
    const uint64_t offsets[]={0,512,1024};
    for(i=0;i<3;i++) {
        first(&s,&p);
        CHECK(c545d_aac_begin(&s,1,42,1,2048-offsets[i],2048,&p)==C545D_AAC_PREROLL);
        CHECK(p.bytes==sizeof b && !memcmp(p.data,b,sizeof b));
        CHECK(p.preceding_sample==1024 && p.first_sample==2048);
        CHECK(p.generation==1 && p.fragment==1);
        CHECK(!s.last_size);
        CHECK(!c545d_aac_edits(&s,3000,&e));
        for(j=0;j<187;j++) {
            CHECK(c545d_aac_commit(&s,1,42,1,2048+(uint64_t)j*1024,1024,a,sizeof a));
        }
        for(j=0;j<2;j++) {
            CHECK(c545d_aac_edits(&s,scales[j],&e));
            CHECK(e.empty_duration==(uint32_t)(offsets[i]*scales[j]/48000));
            CHECK(e.media_duration==(uint32_t)(UINT64_C(191488)*scales[j]/48000u));
            CHECK(e.track_duration==e.empty_duration+e.media_duration);
            CHECK(e.media_start==1024 && e.roll_distance==-1);
        }
        CHECK(!c545d_aac_edits(&s,1000,&e));
        CHECK(c545d_aac_close(&s,1,1,true));
        CHECK(c545d_aac_begin(&s,1,42,2,s.next_sample,s.next_sample,&p)==C545D_AAC_PREROLL);
        CHECK(p.bytes==sizeof a && !memcmp(p.data,a,sizeof a));
        c545d_aac_invalidate(&s);
        CHECK(!s.last_size && s.failed && !s.active);
        CHECK(c545d_aac_begin(&s,1,42,3,0,0,&p)==C545D_AAC_REFUSED);
        CHECK(!p.bytes);
        CHECK(!c545d_aac_epoch(&s,1,42));
        CHECK(c545d_aac_epoch(&s,2,43));
        CHECK(c545d_aac_begin(&s,2,43,0,100,100,&p)==C545D_AAC_FIRST && !p.bytes);
    }
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,2,42,1,2048,2048,&p)==C545D_AAC_REFUSED && !p.bytes);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,43,1,2048,2048,&p)==C545D_AAC_REFUSED && !p.bytes);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,2,2048,2048,&p)==C545D_AAC_REFUSED);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2049,2049,&p)==C545D_AAC_REFUSED);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2047,2047,&p)==C545D_AAC_REFUSED);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2049,2048,&p)==C545D_AAC_REFUSED);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,0,2048,&p)==C545D_AAC_REFUSED);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2048,2048,&p)==C545D_AAC_PREROLL);
    CHECK(!c545d_aac_close(&s,1,1,true)); /* empty */
    CHECK(!s.last_size);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2048,2048,&p)==C545D_AAC_PREROLL);
    CHECK(!c545d_aac_commit(&s,1,42,1,1024,1024,b,sizeof b)); /* replay not original */
    CHECK(s.failed && !s.last_size);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2048,2048,&p)==C545D_AAC_PREROLL);
    CHECK(!c545d_aac_commit(&s,1,42,1,2048,512,a,sizeof a));
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2048,2048,&p)==C545D_AAC_PREROLL);
    CHECK(!c545d_aac_commit(&s,1,42,1,2048,1024,a,C545D_AAC_MAX_BYTES+1u));
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2048,2048,&p)==C545D_AAC_PREROLL);
    CHECK(c545d_aac_commit(&s,1,42,1,2048,1024,a,sizeof a));
    CHECK(!c545d_aac_close(&s,1,1,false) && !s.last_size);
    first(&s,&p);
    CHECK(c545d_aac_begin(&s,1,42,1,2048,2048,&p)==C545D_AAC_PREROLL);
    CHECK(!c545d_aac_epoch(&s,2,43));
    c545d_aac_invalidate(&s);
    CHECK(c545d_aac_epoch(&s,2,43));
    printf("C545D_AAC_ROLLOVER_COMPONENT_PASS,checks=%u,cache_bytes=%zu,graph_bound=0,publication=0\n",checks,sizeof s.last);
    return 0;
}
