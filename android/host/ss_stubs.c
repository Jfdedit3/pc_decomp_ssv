/* Split/Second stubs for host pieces Crashday does not provide, and no-ops for
 * dropped Crashday game thunks (steam, cdr_*, crashday_*). Import rows use the
 * void_shims section (WINAPI_EXPORT in host.h). */
#include "host.h"
#include "cdr_renderer.h"
#include "cdr_vk.h"
#include "cdr_shaderlib.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t ss_scm_fail(void)
{
    void_set_last_error(ERROR_ACCESS_DENIED_);
    return 0;
}

/* ADVAPI32 service control. Every call fails closed. */
WINAPI_EXPORT("advapi32.dll", OpenSCManagerA, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", OpenSCManagerW, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", CreateServiceA, 13) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", CreateServiceW, 13) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", OpenServiceA, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", OpenServiceW, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", StartServiceA, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", StartServiceW, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", ControlService, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", DeleteService, 1) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", CloseServiceHandle, 1) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", QueryServiceStatus, 2) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", QueryServiceStatusEx, 5) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", ChangeServiceConfigA, 11) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", ChangeServiceConfigW, 11) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", ChangeServiceConfig2A, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", QueryServiceConfigA, 4) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", EnumServicesStatusA, 8) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", StartServiceCtrlDispatcherA, 1) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", RegisterServiceCtrlHandlerA, 2) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", RegisterServiceCtrlHandlerExA, 3) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", SetServiceStatus, 2) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", LockServiceDatabase, 1) { return ss_scm_fail(); }
WINAPI_EXPORT("advapi32.dll", UnlockServiceDatabase, 1) { return ss_scm_fail(); }

/* SHELL32 extras. CSIDL_PERSONAL stays in system.c (Documents under userdata). */
WINAPI_EXPORT("shell32.dll", SHGetSpecialFolderPathA, 4)
{
    /* hwnd, path, csidl, fCreate. Personal (0x05) matches SHGetFolderPathA. */
    if ((ARG(2) & 0xFFu) != 0x05u || !ARG(1)) return 0;
    void_utf8_to_ga("C:\\Users\\Player\\Documents", ARG(1), 260);
    return 1;
}

WINAPI_EXPORT("shell32.dll", ShellExecuteA, 6)
{
    void_set_last_error(ERROR_NOT_SUPPORTED_);
    return 0;
}

WINAPI_EXPORT("shell32.dll", ShellExecuteExA, 1)
{
    void_set_last_error(ERROR_NOT_SUPPORTED_);
    return 0;
}

WINAPI_EXPORT("shell32.dll", SHFileOperationA, 1)
{
    void_set_last_error(ERROR_NOT_SUPPORTED_);
    return ERROR_NOT_SUPPORTED_;
}

/* Boot-playlist manual skip. -skipintro selects frontend load before sub_7F8330
 * builds dword_D89C9C, and sub_8A4700 then calls through a NULL vtable.
 * 00418780 is the only consumer of this helper. It runs for playlist entries
 * and is not called from the title screen, frontend background, season or race. */
int ss_port_intro_skip(uint32_t playlist)
{
    const char *skip = getenv("PORT_SKIP_INTRO");
    uint32_t index;
    static uint32_t logged = 0xffffffffu;
    if (!skip || strcmp(skip, "1") != 0) return 0;
    if (!playlist || !void_vm_readable(playlist + 0x23C, 4)) return 0;
    index = MEM32(playlist + 0x23C);
    if (index != logged && index < 8u) {
        void_log("[intro] skipped entry %u", index);
        logged = index;
    }
    return 1;
}

/* Shared hook chain: nothing is installed (same idea as Crashday hooks.c). */
static const void *ss_hook_table[] = { NULL };
const void *const *ss_windows_hooks(void) { return ss_hook_table; }

/* Dropped Crashday shadow menu hook and Steam profile integration. */
void crashday_shadow_reset(void) {}
static char ss_player_name[128] = "Player";
static pthread_mutex_t ss_player_name_lock = PTHREAD_MUTEX_INITIALIZER;
void ss_player_name_copy(char *out, size_t cap)
{
    pthread_mutex_lock(&ss_player_name_lock);
    if (cap) snprintf(out, cap, "%s", ss_player_name);
    pthread_mutex_unlock(&ss_player_name_lock);
}
const char *void_steam_player_name(void)
{
    static _Thread_local char name[128];
    ss_player_name_copy(name, sizeof name);
    return name;
}
void void_steam_player_name_set(const char *name)
{
    pthread_mutex_lock(&ss_player_name_lock);
    snprintf(ss_player_name, sizeof ss_player_name, "%s", name ? name : "Player");
    pthread_mutex_unlock(&ss_player_name_lock);
}
/* Crashday allocator telemetry/purge is absent from the transferred allocator. */
int void_heap_purge_if_due(char *report, size_t cap) { if (cap) report[0] = 0; return 0; }
int void_mem_census(const char *path) { (void)path; return 0; }
void void_mem_summary(char *out, size_t cap) { if (cap) snprintf(out, cap, "telemetry unavailable"); }

#include "ss_livery.inc"
