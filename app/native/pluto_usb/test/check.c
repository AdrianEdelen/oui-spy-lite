#include <assert.h>
#include "../src/receiver.c"
int main(void){
    Rx *rx=pu_new();
    if(pu_open(rx,-1)!=0){puts(pu_error(rx));return 1;}
    uint8_t bins[2048];int64_t meta[8];
    for(int size=256;size<=2048;size*=2){
        int hz=433920000+size;
        if(pu_frame(rx,hz,10000000,-1,size,bins,meta)!=size){puts(pu_error(rx));return 2;}
        assert(meta[0]==hz && meta[1]==10000000);
    }
    pu_free(rx);
    puts("Pluto USB IIO open, retune, FFT 256-2048 and close passed");
}
