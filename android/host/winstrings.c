/* copied from crashday/android/host/winstrings.c 2026-12-05, adapted for split_second_pc */
#include "host.h"

WINAPI_EXPORT("kernel32.dll", lstrcpyW, 2)
{
    uint32_t dst = ARG(0), src = ARG(1), i = 0;
    do { MEM16(dst + 2 * i) = MEM16(src + 2 * i); } while (MEM16(src + 2 * i++));
    return dst;
}

WINAPI_EXPORT("kernel32.dll", lstrcpynW, 3)
{
    uint32_t dst = ARG(0), src = ARG(1), count = ARG(2), i = 0;
    if (!count) return dst;
    for (; i + 1 < count && MEM16(src + 2 * i); ++i) MEM16(dst + 2 * i) = MEM16(src + 2 * i);
    MEM16(dst + 2 * i) = 0;
    return dst;
}

WINAPI_EXPORT("kernel32.dll", lstrcatW, 2)
{
    uint32_t dst = ARG(0), src = ARG(1), i = 0, j = 0;
    while (MEM16(dst + 2 * i)) ++i;
    do { MEM16(dst + 2 * (i + j)) = MEM16(src + 2 * j); } while (MEM16(src + 2 * j++));
    return dst;
}

WINAPI_EXPORT("kernel32.dll", FormatMessageW, 7)
{
    if (!ARG(4) || !ARG(5)) return 0;
    char message[96];
    snprintf(message, sizeof message, "Windows error %u", ARG(0));
    uint32_t length = (uint32_t)strlen(message);
    if (ARG(5) <= length) { void_set_last_error(ERROR_INSUFFICIENT_BUFFER_); return 0; }
    void_utf8_to_gw(message, ARG(4), ARG(5));
    return length;
}

/* wsprintfA is cdecl, like the existing wide formatter. Bound every read
 * and output; Win32 UI formatting has a fixed 1024-character contract. */
RAW_EXPORT("user32.dll", wsprintfA)
{
    uint32_t out=ARG(0),format=ARG(1),arg=2;char result[1024];size_t used=0;int valid=1;
    if(!out||!format){g_eax=(uint32_t)-1;g_esp+=4;return;}
    for(uint32_t i=0;i<4096&&valid;++i){
        if(!void_vm_readable(format+i,1)){valid=0;break;}char c=MEM8(format+i);
        if(!c)break;
        if(c!='%'){if(used>=1023){valid=0;break;}result[used++]=c;continue;}
        char spec[32]="%";unsigned sn=1;int wide=0,is64=0;
        c=MEM8(format+(++i));if(c=='%'){if(used<1023)result[used++]='%';else valid=0;continue;}
        while(c&&strchr("-+ #0123456789.",c)){if(sn<24)spec[sn++]=c;c=MEM8(format+(++i));}
        if(c=='I'&&MEM8(format+i+1)=='6'&&MEM8(format+i+2)=='4'){
            is64=1;spec[sn++]='l';spec[sn++]='l';i+=3;c=MEM8(format+i);
        }else if(c=='l'||c=='h'){wide=c=='l';c=MEM8(format+(++i));}
        if(arg>=34){valid=0;break;}uint32_t v=ARG(arg++);char number[256],*text=NULL;int own=0;
        if(c=='s'||c=='S'){
            if(!v)text="(null)";
            else if(c=='S'||wide){text=void_wstr_utf8(v);own=1;}
            else {text=void_astr_utf8(v);own=1;}
        }else if(c=='c'||c=='C'){number[0]=v&255;number[1]=0;text=number;}
        else if(c && strchr("diuxXop",c)){
            spec[sn++]=c;spec[sn]=0;
            if(is64){if(arg>=34){valid=0;break;}uint64_t n=v|((uint64_t)ARG(arg++)<<32);
                if(c=='d'||c=='i')snprintf(number,sizeof number,spec,(long long)n);
                else snprintf(number,sizeof number,spec,(unsigned long long)n);
            }else if(c=='p')snprintf(number,sizeof number,spec,(void *)(uintptr_t)v);
            else if(c=='d'||c=='i')snprintf(number,sizeof number,spec,(int32_t)v);
            else snprintf(number,sizeof number,spec,v);
            text=number;
        }else valid=0;
        if(valid&&text){size_t n=strlen(text);if(n>1023-used)valid=0;else{memcpy(result+used,text,n);used+=n;}}
        else valid=0;
        if(own)free(text);
    }
    if(valid&&void_vm_writable(out,(uint32_t)used+1)){memcpy(GPTR(out),result,used);MEM8(out+used)=0;g_eax=used;}
    else{void_set_last_error(122);g_eax=(uint32_t)-1;}
    g_esp+=4;
}
