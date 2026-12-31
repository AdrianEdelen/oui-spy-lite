#include <assert.h>
#include "sdr_client.c"
#include "sense_store.h"
#include "sense_core.h"
#include "plmn_names.h"
int main(void){
    sdr_client_t c={.caps_cell=true,.caps_celm=true,.st=SDRC_IDLE,.cell_khz=2140000};
    const char *info="58280565ae0a1c040862130f";
    char line[256];
    sprintf(line,"CELL 2140000 0 63 46 55 %d %s",0x969a800,info);
    on_line(&c,line,1);
    assert(c.cell_ready && !strcmp(c.cell_sib,info) && c.cell_mib==0x969a800);
    assert(!strcmp(plmn_name(c.cell_sib+18),"MTN"));
    c.cell_ready=false;
    on_line(&c,"CELL 2140000 0 63 46 55 1 1",2);
    assert(!c.cell_ready);
    on_line(&c,"CELL 2140000 0 63 46 55",3);
    assert(c.cell_ready && !*c.cell_sib && !c.cell_mib);
    uint8_t id[]={1,2,3},body[256];
    for(int i=0;i<3;i++){
        const char *suffix=i==0?info:i==1?"58280565ae0a1c040862130f001001001001001001001001001001":"bad";
        sprintf(line,"\"kind\":\"cardputer\",\"usb\":3,\"lte\":\"8000000000000000%s\"",suffix);
        size_t n=sense_pack(body,sizeof body,id,1+i,0,line,strlen(line));
        assert(n);
        sense_store_put(body,n,1+i);
        const sense_rec_t *r=sense_store_at(0);
        assert(r);
        if(i==2)assert(!*r->cpz.lte);
        else assert(!strcmp(r->cpz.lte+16,suffix) && valid_sib(r->cpz.lte+16));
    }
    puts("Cell serial and mesh cases passed");
}
