#include "cpz.h"
#include "sense_core.h"
#include <assert.h>
#include <string.h>
int main() {
    char text[SENSE_TEXT_MAX+1], line[SENSE_LINE_MAX];
    uint8_t id[3]={1,2,3}, pkt[SENSE_HDR+SENSE_TEXT_MAX];
    const char *bad[]={"","1 1","1 1 2","1 1 1 1","1 1 1 1 1001","1 1 1 1 1 1","1 1 1 bad","1 1 1 -451 50"};
    for(auto s:bad) assert(!cpzFormat(s,text,sizeof text));
    assert(cpzFormat("725 1 1 -12 600",text,sizeof text));
    assert(strstr(text,"-1.2") && strstr(text,"60.0"));
    assert(cpzFormat("725 1 1",text,sizeof text));
    assert(!strstr(text,"temp_c"));
    size_t n=sense_pack(pkt,sizeof pkt,id,1,0,text,strlen(text));
    assert(n && sense_line(line,sizeof line,pkt,n)>0);
    puts(line);
}
