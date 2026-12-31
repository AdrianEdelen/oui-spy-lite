#pragma once
#include <string.h>
// SIB1 reports are 9 bytes of metadata followed by 1-6 packed PLMNs.
static inline bool valid_sib(const char *s){
    size_t n=strlen(s);
    if(n<24 || n>54 || n%6 || s[4]!='0' || strspn(s,"0123456789abcdef")!=n)return false;
    if(strncmp(s+12,"01",2)<0 || strncmp(s+12,"40",2)>0 ||
       strncmp(s+14,"07",2)>0 || strncmp(s+16,"30",2)>0)return false;
    for(size_t i=18;i<n;i++)
        if(s[i]>'9' && !(i%6==5 && s[i]=='f'))return false;
    return true;
}
