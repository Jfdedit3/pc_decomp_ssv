/* copied from crashday/android/host/misc.c 2026-12-05, adapted for split_second_pc */
#include "host.h"

WINAPI_ORDINAL("comctl32.dll", InitCommonControls, 17, 0) { return 1; }
WINAPI_EXPORT("advapi32.dll", OpenProcessToken, 3)
{
    if (ARG(0) != 0xFFFFFFFFu || !ARG(2) || !void_vm_writable(ARG(2), 4)) {
        void_set_last_error(ARG(0) != 0xFFFFFFFFu ? ERROR_INVALID_HANDLE_ : 998); return 0;
    }
    MEM32(ARG(2)) = void_handle_new(void_object_new(0x5353544b, 0));
    return 1;
}
WINAPI_ORDINAL("advapi32.dll", RtlGenRandom, 36, 2)
{
    if (ARG(1) && (!ARG(0) || !void_vm_writable(ARG(0), ARG(1)))) {
        void_set_last_error(87u);
        return 0;
    }
    arc4random_buf(GPTR(ARG(0)), ARG(1));
    return 1;
}
WINAPI_EXPORT("kernel32.dll", SetConsoleCtrlHandler, 2) { return 1; }
WINAPI_EXPORT("winmm.dll", waveInGetNumDevs, 0) { return 0; }

WINAPI_EXPORT("version.dll", GetFileVersionInfoSizeA, 2) { return 0; }
WINAPI_EXPORT("version.dll", GetFileVersionInfoA, 4) { return 0; }
WINAPI_EXPORT("version.dll", VerQueryValueA, 4) { return 0; }
WINAPI_EXPORT("shell32.dll", DragAcceptFiles, 2) { return 0; }
WINAPI_EXPORT("shell32.dll", DragQueryFileW, 4) { return 0; }
WINAPI_EXPORT("shell32.dll", DragFinish, 1) { return 0; }
WINAPI_EXPORT("shell32.dll", ExtractIconExW, 5) { return 0; }

static uint32_t shell_execute_unavailable(const char *operation)
{
    void_log("[shell] %s is unavailable in the local Android port", operation);
    return 2;
}
WINAPI_EXPORT("shell32.dll", ShellExecuteA, 6) { return shell_execute_unavailable("ShellExecuteA"); }
WINAPI_EXPORT("shell32.dll", ShellExecuteW, 6) { return shell_execute_unavailable("ShellExecuteW"); }

/* The Android sandbox is one non-elevated local user, represented by real
 * guest SID/TOKEN layouts. No host security credentials are exposed. */
static uint32_t sid_bytes(uint32_t sid)
{
    if (!sid || !void_vm_readable(sid, 8) || MEM8(sid) != 1 || MEM8(sid+1) > 15) return 0;
    uint32_t bytes = 8u + 4u * MEM8(sid+1);
    return void_vm_readable(sid, bytes) ? bytes : 0;
}
WINAPI_EXPORT("advapi32.dll", IsValidSid, 1) { return sid_bytes(ARG(0)) != 0; }
WINAPI_EXPORT("advapi32.dll", EqualSid, 2)
{
    uint32_t a=sid_bytes(ARG(0)), b=sid_bytes(ARG(1));
    return a && a==b && !memcmp(GPTR(ARG(0)), GPTR(ARG(1)), a);
}
WINAPI_EXPORT("advapi32.dll", GetSidIdentifierAuthority, 1) { return sid_bytes(ARG(0)) ? ARG(0)+2 : 0; }
WINAPI_EXPORT("advapi32.dll", GetSidSubAuthorityCount, 1) { return sid_bytes(ARG(0)) ? ARG(0)+1 : 0; }
WINAPI_EXPORT("advapi32.dll", GetSidSubAuthority, 2)
{ return sid_bytes(ARG(0)) && ARG(1)<MEM8(ARG(0)+1) ? ARG(0)+8+ARG(1)*4 : 0; }
WINAPI_EXPORT("advapi32.dll", AllocateAndInitializeSid, 11)
{
    if (!ARG(0) || !void_vm_readable(ARG(0),6) || ARG(1)>8 || !ARG(10) || !void_vm_writable(ARG(10),4)) {
        void_set_last_error(ERROR_INVALID_PARAMETER_); return 0;
    }
    uint32_t p=void_galloc(8+4*ARG(1));
    if (!p) { void_set_last_error(ERROR_NOT_ENOUGH_MEMORY_); return 0; }
    MEM8(p)=1; MEM8(p+1)=ARG(1); memcpy(GPTR(p+2),GPTR(ARG(0)),6);
    for (uint32_t i=0;i<ARG(1);++i) MEM32(p+8+4*i)=ARG(2+i);
    MEM32(ARG(10))=p; return 1;
}
WINAPI_EXPORT("advapi32.dll", FreeSid, 1) { if (ARG(0)) void_gfree(ARG(0)); return 0; }
WINAPI_EXPORT("advapi32.dll", OpenThreadToken, 4)
{ void_set_last_error(1008); return 0; /* ERROR_NO_TOKEN: threads do not impersonate. */ }
WINAPI_EXPORT("advapi32.dll", GetTokenInformation, 5)
{
    if (!void_handle_get(ARG(0),0x5353544b)) { void_set_last_error(ERROR_INVALID_HANDLE_); return 0; }
    uint32_t kind=ARG(1), out=ARG(2), need;
    switch(kind) {
    case 1: need=36; break; /* TOKEN_USER + S-1-5-21-1-2-3-1000 */
    case 2: need=28; break; /* one BUILTIN\\Users group */
    case 3: need=4; break;
    case 4: case 5: need=32; break;
    case 8: case 9: case 12: case 18: case 20: case 21: need=4; break;
    case 25: need=20; break;
    default: void_set_last_error(ERROR_INVALID_PARAMETER_); return 0;
    }
    if (!ARG(4) || !void_vm_writable(ARG(4),4)) { void_set_last_error(998); return 0; }
    MEM32(ARG(4))=need;
    if (!out || ARG(3)<need) { void_set_last_error(122); return 0; }
    if (!void_vm_writable(out,need)) { void_set_last_error(998); return 0; }
    memset(GPTR(out),0,need);
    if (kind==1 || kind==4 || kind==5) {
        uint32_t p=out+(kind==1?8:4); MEM32(out)=p;
        MEM8(p)=1; MEM8(p+1)=5; MEM8(p+7)=5;
        MEM32(p+8)=21; MEM32(p+12)=1; MEM32(p+16)=2; MEM32(p+20)=3; MEM32(p+24)=1000;
    } else if (kind==2) {
        MEM32(out)=1; MEM32(out+4)=out+12; MEM32(out+8)=7;
        MEM8(out+12)=1; MEM8(out+13)=2; MEM8(out+19)=5; MEM32(out+20)=32; MEM32(out+24)=545;
    } else if (kind==25) {
        MEM32(out)=out+8; MEM32(out+4)=0x60; MEM8(out+8)=1; MEM8(out+9)=1;
        MEM8(out+15)=16; MEM32(out+16)=8192;
    } else MEM32(out)=kind==8?1:kind==9?2:kind==18?3:0;
    return 1;
}
