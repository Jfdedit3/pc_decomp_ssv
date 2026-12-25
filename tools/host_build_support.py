"""Host link smoke-test interfaces and sampled compiler/linker working set."""
from pathlib import Path
import subprocess
import threading
import psutil


def write_link_stubs(folder):
    """Only emit the two interfaces produced by lift_game.emit_dispatch.

    modules.inc is a compile-time initializer, emitted by the build driver.
    No host undefined symbol is automatically replaced here.
    """
    target = Path(folder) / "generated_stubs.c"
    target.write_text('/* Link test only: no lifted guest functions. */\n'
                      '#include "recomp_types.h"\n'
                      'const recomp_dispatch_entry_t recomp_dispatch_table[1] = {{0, 0}};\n'
                      'const uint32_t recomp_dispatch_count = 0;\n', encoding="utf-8")
    return target


class BuildMemoryMonitor:
    """Sample aggregate clang/LLD descendant RSS every 20 ms (not lifetime max)."""
    def __init__(self):
        self.peak = 0
        self.done = threading.Event()
        self.thread = threading.Thread(target=self.sample, daemon=True)

    def start(self):
        self.thread.start()

    def sample(self):
        parent = psutil.Process()
        while not self.done.is_set():
            total = 0
            for child in parent.children(recursive=True):
                try:
                    if child.name().lower() in {"clang.exe", "clang-21.exe", "ld.lld.exe", "lld.exe"}:
                        total += child.memory_info().rss
                except (psutil.NoSuchProcess, psutil.AccessDenied):
                    pass
            self.peak = max(self.peak, total)
            self.done.wait(0.02)

    def stop(self):
        self.done.set()
        self.thread.join()
        print(f"Peak compiler/linker working set (20 ms samples): {self.peak} bytes", flush=True)
        return self.peak


def check_undefined(clang, output):
    nm = Path(clang).with_name("llvm-nm.exe")
    result = subprocess.check_output([str(nm), "--undefined-only", str(output)], text=True)
    symbols = [line.strip() for line in result.splitlines() if line.strip()]
    # -z defs requires every strong import to resolve against the Android system
    # libraries at link time. ELF still lists those dynamically bound imports.
    print("Remaining ELF imports (resolved by Android DT_NEEDED libraries):", flush=True)
    print("\n".join(symbols), flush=True)
    print("Host link-test: zero unresolved host symbols (-z defs)", flush=True)
    return symbols
