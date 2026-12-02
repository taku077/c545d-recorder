#include "c545d_audio_identity_ci.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(int argc,char **argv){
    uint8_t b[C545D_AUDIO_ID_BYTES];
    if(argc==2 && !strcmp(argv[1],"--emit")){
        for(unsigned i=0;i<C545D_AUDIO_ID_LIMIT;i++){
            if(!c545d_audio_id_fill(b,sizeof b,i)||fwrite(b,1,sizeof b,stdout)!=sizeof b)return 3;
        }
        return 0;
    }
    if(argc==2 && !strcmp(argv[1],"--read")){
        for(unsigned i=0;i<C545D_AUDIO_ID_LIMIT;i++){
            if(fread(b,1,sizeof b,stdin)!=sizeof b||c545d_audio_id_read(b,sizeof b)!=(int)i)return 3;
        }
        if(fgetc(stdin)!=EOF||ferror(stdin))return 3;
        puts("C545D_AUDIO_ID_PCMA_PASS,ids=256,publication=0");return 0;
    }
    if(argc!=1)return 3;
    for(unsigned i=0;i<C545D_AUDIO_ID_LIMIT;i++){
        assert(c545d_audio_id_fill(b,sizeof b,i));assert(c545d_audio_id_read(b,sizeof b)==(int)i);
    }
    memset(b,0,sizeof b);assert(c545d_audio_id_read(b,sizeof b)==-1);
    assert(c545d_audio_id_read(b,sizeof b-1)==-1);
    assert(c545d_audio_id_read(NULL,sizeof b)==-1);
    assert(!c545d_audio_id_fill(b,sizeof b,256));
    assert(!c545d_audio_id_fill(b,sizeof b-1,0));
    puts("C545D_AUDIO_ID_SELFTEST_PASS,ids=256,negative=5,publication=0");return 0;
}
