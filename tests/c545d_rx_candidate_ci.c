#include "../native/recorder/c545d_audio_input_watch.h"
#include <assert.h>
#include <stdio.h>
/* Replay numeric Windows synthetic observations, run46961933577.
 * Historical pending was not logged; zero is a replay assumption, not proof.
 * New runtime records actual pending state separately. */
static const C545dRxRow trial0[]={
    {0, {197,197,62}, {37,37,62}, {37,37,62}, 0, {0,0,0}, 0},
    {218, {208,212,68}, {39,40,68}, {39,40,68}, 0, {0,0,0}, 0},
    {422, {208,227,73}, {39,43,73}, {39,43,73}, 0, {0,0,0}, 0},
    {625, {208,247,78}, {39,47,78}, {39,47,78}, 0, {0,0,0}, 0},
    {828, {208,262,83}, {39,49,83}, {39,49,83}, 0, {0,0,0}, 0},
    {1031, {208,272,87}, {39,50,87}, {39,49,87}, 2, {0,0,0}, 0},
    {1265, {208,292,93}, {39,50,93}, {39,49,93}, 2, {0,0,0}, 0},
    {1484, {208,307,99}, {39,50,98}, {39,49,98}, 2, {0,0,0}, 0},
    {1687, {208,327,104}, {39,50,99}, {39,49,98}, 6, {0,20,0}, 0},
    {1906, {208,347,109}, {39,50,99}, {39,49,98}, 6, {0,40,1}, 0},
    {2109, {208,362,114}, {39,50,99}, {39,49,98}, 6, {0,55,6}, 0},
    {2343, {208,377,120}, {39,50,99}, {39,49,98}, 6, {0,70,12}, 0},
    {2562, {208,392,125}, {39,50,99}, {39,49,98}, 6, {0,85,17}, 0},
    {2781, {208,407,131}, {39,50,99}, {39,49,98}, 6, {0,100,23}, 0},
    {3000, {208,427,136}, {39,50,99}, {39,49,98}, 6, {0,120,28}, 0},
    {3218, {208,442,142}, {39,50,99}, {39,49,98}, 6, {0,135,34}, 0},
    {3437, {208,457,147}, {39,50,99}, {39,49,98}, 6, {0,150,39}, 0},
    {3656, {208,459,153}, {39,50,99}, {39,49,98}, 6, {0,151,45}, 0},
    {3859, {208,459,158}, {39,50,99}, {39,49,98}, 6, {0,151,50}, 0},
    {3859, {208,459,158}, {39,50,99}, {39,49,98}, 6, {0,151,50}, 0},
};
static const C545dRxRow trial1[]={
    {0, {222,222,70}, {42,42,70}, {42,42,70}, 0, {0,0,0}, 0},
    {219, {237,237,75}, {45,45,75}, {45,45,75}, 0, {0,0,0}, 0},
    {454, {257,238,81}, {48,45,80}, {48,45,80}, 0, {0,0,0}, 0},
    {657, {272,238,86}, {51,45,86}, {51,45,86}, 0, {0,0,0}, 0},
    {875, {287,238,92}, {55,45,92}, {55,45,92}, 0, {0,0,0}, 0},
    {1079, {302,238,97}, {56,45,97}, {55,45,97}, 1, {0,0,0}, 0},
    {1313, {327,238,102}, {56,45,102}, {55,45,102}, 1, {0,0,0}, 0},
    {1532, {342,238,108}, {56,45,107}, {55,45,107}, 1, {0,0,0}, 0},
    {1750, {357,238,113}, {56,45,108}, {55,45,107}, 5, {15,0,0}, 0},
    {1969, {372,238,119}, {56,45,108}, {55,45,107}, 5, {30,0,2}, 0},
    {2188, {392,238,124}, {56,45,108}, {55,45,107}, 5, {50,0,7}, 0},
    {2407, {407,238,130}, {56,45,108}, {55,45,107}, 5, {65,0,13}, 0},
    {2625, {422,238,135}, {56,45,108}, {55,45,107}, 5, {80,0,18}, 0},
    {2844, {442,238,141}, {56,45,108}, {55,45,107}, 5, {100,0,24}, 0},
    {3063, {457,238,146}, {56,45,108}, {55,45,107}, 5, {115,0,29}, 0},
    {3282, {477,238,152}, {56,45,108}, {55,45,107}, 5, {135,0,35}, 0},
    {3516, {492,238,157}, {56,45,108}, {55,45,107}, 5, {150,0,40}, 0},
    {3735, {494,238,163}, {56,45,108}, {55,45,107}, 5, {151,0,46}, 0},
    {3954, {494,238,168}, {56,45,108}, {55,45,107}, 5, {151,0,51}, 0},
    {3954, {494,238,169}, {56,45,108}, {55,45,107}, 5, {151,0,52}, 0},
};
static const C545dRxRow trial2[]={
    {0, {212,212,66}, {40,40,66}, {40,40,66}, 0, {0,0,0}, 0},
    {250, {232,227,71}, {43,43,71}, {43,43,71}, 0, {0,0,0}, 0},
    {500, {247,247,71}, {46,46,71}, {46,46,71}, 0, {0,0,0}, 0},
    {719, {262,262,71}, {50,50,71}, {50,50,71}, 0, {0,0,0}, 0},
    {969, {282,282,71}, {53,53,71}, {53,53,71}, 0, {0,0,0}, 0},
    {1172, {297,297,71}, {57,57,71}, {57,57,71}, 0, {0,0,0}, 0},
    {1375, {312,312,71}, {60,60,71}, {60,60,71}, 0, {0,0,0}, 0},
    {1578, {332,332,71}, {63,63,71}, {63,63,71}, 0, {0,0,0}, 0},
    {1781, {347,347,71}, {66,66,71}, {66,66,71}, 0, {0,0,0}, 0},
    {2031, {367,367,71}, {69,69,71}, {69,69,71}, 0, {0,0,0}, 0},
    {2234, {382,382,71}, {73,73,71}, {73,73,71}, 0, {0,0,0}, 0},
    {2437, {397,397,71}, {76,76,71}, {76,76,71}, 0, {0,0,0}, 0},
    {2641, {412,412,71}, {79,79,71}, {79,79,71}, 0, {0,0,0}, 0},
    {2844, {427,427,71}, {82,82,71}, {82,82,71}, 0, {0,0,0}, 0},
    {3047, {442,442,71}, {85,85,71}, {85,85,71}, 0, {0,0,0}, 0},
    {3297, {462,462,71}, {88,88,71}, {88,88,71}, 0, {0,0,0}, 0},
    {3500, {482,482,71}, {92,92,71}, {92,92,71}, 0, {0,0,0}, 0},
    {3750, {502,502,71}, {95,95,71}, {95,95,71}, 0, {0,0,0}, 0},
    {3969, {517,517,71}, {99,99,71}, {99,99,71}, 0, {0,0,0}, 0},
    {4172, {532,532,71}, {102,102,71}, {102,102,71}, 0, {0,0,0}, 0},
    {4375, {547,547,71}, {105,105,71}, {105,105,71}, 0, {0,0,0}, 0},
    {4578, {562,562,71}, {107,107,71}, {106,106,71}, 3, {0,0,0}, 0},
    {4797, {582,577,71}, {107,107,71}, {106,106,71}, 3, {0,0,0}, 0},
    {5016, {597,597,71}, {107,107,71}, {106,106,71}, 3, {0,0,0}, 0},
    {5203, {612,612,71}, {107,107,71}, {106,106,71}, 3, {10,10,0}, 0},
};
static C545dRxHistory replay(const C545dRxRow *r,unsigned n){
    C545dRxHistory h;
    c545d_rx_begin(&h,1);
    for(unsigned j=0;j<n;j++)assert(c545d_rx_record(&h,1,&r[j]));
    return h;
}
#define LEN(x) ((unsigned)(sizeof(x)/sizeof((x)[0])))
/* Synthetic numeric startup controls, not an actual RTSP handshake. */
static void verify_audio_startup_absence(void){
    C545dEpochGate e={0};assert(c545d_epoch_begin(&e,2));
    for(unsigned mode=0;mode<15;mode++){
        C545dRxHistory h;c545d_rx_begin(&h,mode==14?1:2);
        C545dEpochGate epoch=e;
        if(mode==10)assert(c545d_epoch_request(&epoch,C545D_E_OPERATOR));
        if(mode==11)assert(c545d_epoch_accept(&epoch,2,0));
        if(mode==12)assert(c545d_epoch_fragment(&epoch,2,true));
        bool qualified=false;
        for(unsigned j=0;j<=12;j++){
            C545dRxRow row={0};
            row.tick=j*200u;
            row.ingress[0]=row.ingress[1]=100+j*5;
            row.pulled[0]=row.pulled[1]=10+j;
            if(mode==1)row.ingress[2]=1;
            if(mode==2)row.pulled[2]=1;
            if(mode==3)row.ingress[1]=100;
            if(mode==4)row.pulled[1]=10;
            if(mode==5)row.pressure=1;
            if(mode==6)row.queued[2]=1;
            if(mode==7)row.pending=4;
            if(mode==8)row.tick=j*600u;
            if(mode==9)row.admitted[0]=1;
            if(mode==13)row.ingress[0]=UINT64_MAX;
            qualified=c545d_audio_startup_absent(&h,&epoch,&row,7,7,j==12,true);
            if(j<12)assert(!qualified);
        }
        assert(qualified==(mode==0));
        assert(!c545d_audio_startup_absent(&h,&epoch,NULL,7,7,true,true));
    }
    C545dRxHistory h;c545d_rx_begin(&h,2);
    C545dRxRow row={0};
    for(unsigned j=0;j<13;j++){
        row.tick=j*200u;row.ingress[0]=row.ingress[1]=j+1;
        row.pulled[0]=row.pulled[1]=j+1;
        assert(!c545d_audio_startup_absent(&h,&e,&row,7,7,false,true));
    }
    assert(!c545d_audio_startup_absent(&h,&e,&row,3,7,true,true));
    assert(!c545d_audio_startup_absent(&h,&e,&row,7,3,true,true));
    assert(!c545d_audio_startup_absent(&h,&e,&row,7,7,true,false));
    assert(c545d_audio_startup_absent(&h,&e,&row,7,7,true,true));
    puts("C545D_AUDIO_STARTUP_ABSENCE_PASS,positive=2,negative=17,actual_rtsp=0,publication=0");
}
int main(void){
    verify_audio_startup_absence();
    C545dRxHistory a=replay(trial0,LEN(trial0)),b=replay(trial1,LEN(trial1)),c=replay(trial2,LEN(trial2));
    assert(c545d_rx_candidate(&a).mask==1);
    assert(c545d_rx_candidate(&b).mask==2);
    assert(c545d_rx_candidate(&c).mask==4);
    C545dRxHistory x=a;
    x.row[x.n-1].pending|=1;assert(c545d_rx_candidate(&x).mask==0);
    x=a;x.row[x.n-1].pressure|=1;assert(c545d_rx_candidate(&x).mask==0);
    x=a;x.row[x.n-1].queued[0]=1;assert(c545d_rx_candidate(&x).mask==0);
    x=a;x.row[x.n-1].ingress[0]++;assert(c545d_rx_candidate(&x).mask==0);
    x=a;x.row[x.n-1].pulled[0]++;assert(c545d_rx_candidate(&x).mask==0);
    x=a;for(unsigned j=0;j<x.n;j++)x.row[j].ingress[1]=x.row[0].ingress[1];assert(c545d_rx_candidate(&x).mask==0);
    x=a;x.n=2;assert(!c545d_rx_candidate(&x).valid);
    x=a;C545dRxRow row=x.row[x.n-1];row.tick+=1000;assert(c545d_rx_record(&x,1,&row));assert(!c545d_rx_candidate(&x).valid);
    x=a;row=x.row[x.n-1];row.ingress[0]=0;assert(!c545d_rx_record(&x,1,&row));assert(!c545d_rx_candidate(&x).valid);
    x=a;row=x.row[x.n-1];row.tick--;assert(!c545d_rx_record(&x,1,&row));assert(!c545d_rx_candidate(&x).valid);
    C545dEpochGate epoch={0};
    assert(c545d_epoch_begin(&epoch,1));
    const C545dTrackCause audio_silent={0,4}, withheld={4,0};
    C545dRxCandidate obs=c545d_rx_candidate(&c);
    assert(c545d_audio_input_classify(obs,&epoch,7,4,0,audio_silent)==C545D_AUDIO_INPUT_ABSENT);
    assert(c545d_audio_input_classify(obs,&epoch,7,0,0,audio_silent)==C545D_AUDIO_INPUT_UNKNOWN);
    assert(c545d_audio_input_classify(obs,&epoch,7,4,1,audio_silent)==C545D_AUDIO_INPUT_PRESSURE);
    assert(c545d_audio_input_classify(obs,&epoch,7,4,0,withheld)==C545D_AUDIO_INPUT_PRESSURE);
    assert(c545d_audio_input_classify(obs,&epoch,3,4,0,audio_silent)==C545D_AUDIO_INPUT_EOS);
    assert(c545d_audio_input_classify(obs,&epoch,7,8,0,audio_silent)==C545D_AUDIO_INPUT_UNKNOWN);
    assert(c545d_audio_input_classify((C545dRxCandidate){0},&epoch,7,4,0,audio_silent)==C545D_AUDIO_INPUT_UNKNOWN);
    assert(c545d_audio_input_classify(c545d_rx_candidate(&a),&epoch,7,0,0,(C545dTrackCause){0})==
        C545D_AUDIO_INPUT_PROGRESS);

    x=c;
    row=x.row[x.n-1];
    row.tick+=200;
    row.ingress[2]++;
    row.pulled[2]++;
    row.admitted[2]++;
    assert(c545d_rx_record(&x,1,&row));
    assert(c545d_audio_input_classify(c545d_rx_candidate(&x),&epoch,7,4,0,audio_silent)==
        C545D_AUDIO_INPUT_PROGRESS);

    x=c;
    for(unsigned j=0;j<x.n;j++){
        row.tick=x.row[j].tick;
        x.row[j]=x.row[0];
        x.row[j].tick=row.tick;
    }
    assert(c545d_audio_input_classify(c545d_rx_candidate(&x),&epoch,7,7,0,(C545dTrackCause){0,7})==
        C545D_AUDIO_INPUT_ALL_QUIET);

    x=c;
    x.row[x.n-1].queued[2]=1;
    assert(c545d_audio_input_classify(c545d_rx_candidate(&x),&epoch,7,4,0,audio_silent)==
        C545D_AUDIO_INPUT_PRESSURE);

    const C545dEpochReason terminal[]={C545D_E_OPERATOR,C545D_E_DOMAIN,C545D_E_STALL,C545D_E_MUX_REFUSAL};
    for(unsigned k=0;k<LEN(terminal);k++){
        C545dEpochGate stopped=epoch;
        assert(c545d_epoch_request(&stopped,terminal[k]));
        assert(c545d_audio_input_classify(obs,&stopped,7,4,0,audio_silent)==C545D_AUDIO_INPUT_TERMINAL);
        assert(!c545d_epoch_request_audio_loss(&stopped,1,4,true));
        assert(!c545d_epoch_recoverable(&stopped));
    }
    assert(!c545d_epoch_request_audio_loss(&epoch,1,4,true)); /* No accepted batch or MP4. */

    uint64_t packets=INT32_MAX;
    c545d_rx_count_add(&packets,10);
    assert(packets==UINT64_C(2147483657));
    packets=UINT64_MAX-3;
    c545d_rx_count_add(&packets,2);
    assert(packets==UINT64_MAX-1);
    c545d_rx_count_add(&packets,10);
    c545d_rx_count_add(&packets,1);
    assert(packets==UINT64_MAX);
    x=c;row=x.row[x.n-1];row.ingress[2]=packets;
    assert(!c545d_rx_record(&x,1,&row)&&x.bad&&!c545d_rx_candidate(&x).valid);
    x=c;row=x.row[x.n-1];row.pressure=8;
    assert(!c545d_rx_record(&x,1,&row)&&x.bad);

    c545d_rx_begin(&x,2);
    assert(x.n==0&&!x.bad&&!c545d_rx_candidate(&x).valid);
    assert(!c545d_rx_record(&x,1,&trial2[0])&&!x.bad);
    for(unsigned j=0;j<LEN(trial2);j++)assert(c545d_rx_record(&x,2,&trial2[j]));
    C545dRxCandidate newer=c545d_rx_candidate(&x);
    assert(newer.mask==4&&newer.generation==2&&x.n==C545D_RX_HISTORY);
    assert(c545d_audio_input_classify(newer,&epoch,7,4,0,audio_silent)==C545D_AUDIO_INPUT_UNKNOWN);
    printf("C545D_RX_CANDIDATE_SELFTEST_PASS,replay=3,negative=10,publication=0\n");
    puts("C545D_AUDIO_INPUT_WATCH_PASS,windows_ms=2000-2500,history=16,generation=1,pressure=1,stop_and_fault=1,saturation=1");
    return 0;
}
