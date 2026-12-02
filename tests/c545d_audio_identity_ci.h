/* Synthetic-only 8 kHz mono S16LE, 320 samples per block. No retained media. */
#ifndef C545D_AUDIO_IDENTITY_CI_H
#define C545D_AUDIO_IDENTITY_CI_H
#include <stddef.h>
#include <stdint.h>
#include <math.h>
#define C545D_AUDIO_ID_LIMIT 256u
#define C545D_AUDIO_ID_BYTES 640u
#define C545D_AUDIO_ID_PI 3.14159265358979323846
static inline int c545d_audio_id_fill(uint8_t *p,size_t bytes,unsigned id){
    if(!p||bytes!=C545D_AUDIO_ID_BYTES||id>=C545D_AUDIO_ID_LIMIT)return 0;
    for(unsigned j=0;j<320;j++){
        double t=2*C545D_AUDIO_ID_PI*j/8000;
        int v=(int)lround(7000*(sin(t*(300+100*(id%16)))+sin(t*(2100+100*(id/16)))));
        uint16_t u=(uint16_t)v;
        p[2*j]=(uint8_t)u;p[2*j+1]=(uint8_t)(u>>8);
    }
    return 1;
}
/* Independent measurement of the central 20 ms. Ambiguity is not an ID. */
static inline int c545d_audio_id_read(const uint8_t *p,size_t bytes){
    if(!p||bytes!=C545D_AUDIO_ID_BYTES)return -1;
    int v[160];double energy=0;
    for(unsigned j=0;j<160;j++){
        unsigned pos=2*(80+j);int x=(int)p[pos]+256*(int)p[pos+1];
        v[j]=x>=32768?x-65536:x;energy+=(double)v[j]*v[j];
    }
    if(energy/160<1000000)return -1;
    unsigned result=0;
    for(unsigned band=0;band<2;band++){
        double best=0,second=0;unsigned digit=0;
        for(unsigned k=0;k<16;k++){
            double re=0,im=0,w=2*C545D_AUDIO_ID_PI*((band?2100:300)+100*k)/8000;
            for(unsigned j=0;j<160;j++){re+=v[j]*cos(w*j);im+=v[j]*sin(w*j);}
            double power=re*re+im*im;
            if(power>best){second=best;best=power;digit=k;}
            else if(power>second)second=power;
        }
        if(best<4*(second>1?second:1))return -1;
        result+=band?16*digit:digit;
    }
    return (int)result;
}
#endif
