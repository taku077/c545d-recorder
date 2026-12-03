/* CI-only model of pre-enqueue gap classification on the common mapped clock.
 * Not a recorder control path. No new recovery or publication permission. */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#define GAP_NS UINT64_C(300000000)
#define NONE UINT64_MAX

typedef enum { G_OK, G_BOUNDARY, G_INVALID, G_FROZEN } Decision;
typedef struct {
    uint64_t generation, last[3], admitted[3];
    unsigned seen;
    bool frozen;
} Guard;

/* Caller has already validated trusted clock/domain and mapped PTS. Only
 * video has the videorate cap; audio retains its existing validation. */
static Decision preview(const Guard *g, uint64_t generation, unsigned track, uint64_t next) {
    if (!g || !generation || generation != g->generation || track >= 3 ||
        next == NONE || g->seen > 7 || g->admitted[track] == UINT64_MAX) return G_INVALID;
    if (g->frozen) return G_FROZEN;
    if (!(g->seen & (1u << track))) return G_OK;
    uint64_t last = g->last[track];
    if (last == NONE || next <= last) return G_INVALID;
    return track < 2 && next-last > GAP_NS ? G_BOUNDARY : G_OK;
}
/* Model the single serialized producer: a FULL/failed enqueue never commits
 * the clock/count; a boundary freezes ALL three tracks before any enqueue.
 * No reset operation here; actual lifecycle must separately authorize it. */
static Decision offer(Guard *g, uint64_t generation, unsigned track, uint64_t next, bool pushed) {
    Decision d=preview(g,generation,track,next);
    if(d==G_BOUNDARY) g->frozen=true;
    if(d==G_OK && pushed){g->last[track]=next;g->seen|=1u<<track;g->admitted[track]++;}
    return d;
}

static unsigned tests,failed;
#define CHECK(x) do { ++tests; if(!(x)){++failed;fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);} } while(0)
static uint64_t pts(unsigned side,unsigned id){
    unsigned pivot=side?42:38;
    uint64_t base=side?28890028:9768580;
    return base+(uint64_t)(id<pivot?id:pivot)*66666666+
        ((uint64_t)(id>pivot?id-pivot:0)*1000000000+(side?(id==43?15:0):14))/15;
}
int main(void){
    for(unsigned side=0;side<2;side++){
        Guard g={.generation=3};
        unsigned last=side?68:69;
        for(unsigned id=0;id<=last;id++) CHECK(offer(&g,3,side,pts(side,id),true)==G_OK);
        CHECK(offer(&g,3,1-side,pts(1-side,0),true)==G_OK);
        CHECK(offer(&g,3,2,0,true)==G_OK);
        Guard prior=g;
        CHECK(preview(&g,3,side,pts(side,90))==G_BOUNDARY);
        CHECK(!memcmp(&g,&prior,sizeof g));
        CHECK(offer(&g,3,side,pts(side,90),false)==G_BOUNDARY);
        CHECK(g.frozen && g.admitted[side]==last+1 && g.last[side]==pts(side,last));
        CHECK(offer(&g,3,1-side,pts(1-side,1),true)==G_FROZEN);
        CHECK(offer(&g,3,2,40000000,true)==G_FROZEN);
        CHECK(offer(&g,3,side,pts(side,91),true)==G_FROZEN);
        CHECK(g.admitted[1-side]==1 && g.admitted[2]==1);
    }
    Guard g={.generation=3};
    CHECK(offer(&g,3,0,100,true)==G_OK);
    Guard prior=g;
    CHECK(offer(&g,3,0,100+GAP_NS,false)==G_OK);
    CHECK(!memcmp(&g,&prior,sizeof g));
    CHECK(offer(&g,3,0,100+GAP_NS,true)==G_OK);
    CHECK(g.last[0]==100+GAP_NS && g.admitted[0]==2);
    CHECK(preview(&g,3,0,g.last[0]+GAP_NS+1)==G_BOUNDARY);
    CHECK(preview(&g,3,0,g.last[0])==G_INVALID);
    CHECK(preview(&g,3,0,g.last[0]-1)==G_INVALID);
    CHECK(preview(&g,4,0,g.last[0]+1)==G_INVALID);
    CHECK(preview(&g,3,3,1)==G_INVALID);
    CHECK(preview(&g,3,1,NONE)==G_INVALID);
    CHECK(offer(&g,3,2,0,true)==G_OK);
    CHECK(offer(&g,3,2,1000000000,true)==G_OK); /* unchanged audio policy */
    CHECK(offer(&g,3,1,NONE-10,true)==G_OK);
    CHECK(preview(&g,3,1,NONE-1)==G_OK);
    CHECK(preview(&g,3,1,NONE)==G_INVALID);
    g.admitted[1]=UINT64_MAX;
    CHECK(preview(&g,3,1,NONE-1)==G_INVALID);
    CHECK(!g.frozen);
    printf("C545D_GAP_PREFLIGHT_MODEL,checks=%u,failed=%u,publication=0,recovery=0\n",tests,failed);
    return failed?1:0;
}
