#include "../src/fm.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    for(int narrow=0;narrow<2;narrow++){
        FmRx state={0};
        double phase=0,signal=0,total=0,ref=0;
        int index=0;
        int16_t iq[32768],pcm[329];
        for(int pass=0;pass<30;pass++){
            for(int j=0;j<16384;j++){
                phase+=2*M_PI*(narrow?2000:40000)*sin(2*M_PI*500*(pass*16384+j)/2400000)/2400000;
                iq[2*j]=lrint(1200*cos(phase));iq[2*j+1]=lrint(1200*sin(phase));
            }
            int n=fm_decode(&state,iq,16384,narrow,100000000,pcm);
            assert(n>=327&&n<=328);
            for(int i=0;i<n;i++,index++)if(index>1000){
                double expected=sin(2*M_PI*500*index/48000);
                signal+=pcm[i]*expected;total+=(double)pcm[i]*pcm[i];ref+=expected*expected;
            }
        }
        assert(index==30*16384/50);
        printf("%s correlation %.3f\n",narrow?"NFM":"WFM",signal/sqrt(total*ref));
        assert(signal/sqrt(total*ref)>.8);
    }
}
