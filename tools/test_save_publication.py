"""Run the production save-close transaction with real temporary files.

Only POSIX calls are bridged to Python on Windows; the decision to sync, replace,
retain or discard a save is the actual file_destroy body from files.c.
"""
import ctypes
import os
from pathlib import Path
import subprocess
import tempfile
import _ctypes

ROOT = Path(__file__).resolve().parents[1]
BIN = Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'


def run():
    original = (ROOT / 'android/host/files.c').read_text()
    start = original.index('static void file_destroy(')
    end = original.index('\nstatic uint32_t file_handle', start)
    production = original[start:end]
    harness = r'''
#include <stdint.h>
#include <stddef.h>
typedef struct { int fd, std_stream; char *save_destination; int save_failed;
                 char *host_path; int delete_on_close; uint32_t granted_access; } file_t;
typedef struct { void *data; } void_object;
static unsigned save_writers;
static int (*io)(int, int, const char *, const char *);
static int fsync(int fd) { return io(1, fd, 0, 0); }
static int close(int fd) { return io(2, fd, 0, 0); }
static int rename(const char *a, const char *b) { return io(3, 0, a, b); }
static int unlink(const char *a) { return io(4, 0, a, 0); }
static void sync_parent(const char *a) { io(5, 0, a, 0); }
static int file_restore_kept_times(file_t *f) { (void)f; return 0; }
#define listing_forget_parent(a,b) ((void)0)
#define void_log(...) ((void)0)
#define free(a) ((void)0)
'''
    harness += production
    harness += r'''
unsigned test_destroy(int fd, char *temporary, char *destination, int failed,
                      int (*callback)(int, int, const char *, const char *)) {
    file_t f = {0}; f.fd = fd; f.host_path = temporary;
    f.save_destination = destination; f.save_failed = failed;
    void_object object = {&f}; io = callback; save_writers = 1;
    file_destroy(&object); return save_writers;
}
'''
    with tempfile.TemporaryDirectory(prefix='save-publication-') as name:
        temp = Path(name); source = temp / 'test.c'; source.write_text(harness)
        subprocess.run([str(BIN / 'clang.exe'), '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-O2', '-c', str(source), '-o', str(temp / 'test.obj')], check=True)
        subprocess.run([str(BIN / 'ld.lld.exe'), '-flavor', 'link', '/dll', '/noentry', '/nodefaultlib', '/export:test_destroy', '/out:' + str(temp / 'test.dll'), str(temp / 'test.obj')], check=True)
        lib = ctypes.CDLL(str(temp / 'test.dll'))
        callback_type = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_char_p, ctypes.c_char_p)
        lib.test_destroy.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int, callback_type]
        lib.test_destroy.restype = ctypes.c_uint
        try:
            for failure in ('none', 'write', 'sync', 'rename'):
                events = []
                destination = temp / 'profile.sav'; destination.write_bytes(b'previous progress')
                pending = temp / 'profile.sav.pending-test'; pending.write_bytes(b'new progress')
                @callback_type
                def io(op, fd, a, b):
                    events.append(op)
                    if op == 1:
                        if failure == 'sync': return -1
                        os.fsync(fd)
                    elif op == 2: os.close(fd)
                    elif op == 3:
                        if failure == 'rename': return -1
                        os.replace(os.fsdecode(a), os.fsdecode(b))
                    elif op == 4: os.unlink(os.fsdecode(a))
                    return 0
                fd = os.open(pending, os.O_RDWR | os.O_BINARY)
                assert lib.test_destroy(fd, os.fsencode(pending), os.fsencode(destination), failure == 'write', io) == 0
                assert destination.read_bytes() == (b'new progress' if failure == 'none' else b'previous progress')
                assert not pending.exists()
                assert 2 in events
                if failure == 'none': assert events[:3] == [1, 2, 3] and 5 in events
        finally:
            _ctypes.FreeLibrary(lib._handle)
    print('PASS: production save publication, sync-before-replace, failed write/sync/rename retain prior progress')


if __name__ == '__main__':
    run()
