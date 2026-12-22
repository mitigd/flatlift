"""An optimized lifted polling loop must observe checkpoint memory updates."""
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parent.parent
build = pathlib.Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="flatlift-spin-") as tmp:
    work = pathlib.Path(tmp)
    source = work / "spin.S"
    source.write_text('''
.intel_syntax noprefix
.section .text
.global _start
_start:
    mov BYTE PTR [0x10010], 0
poll:
    mov al, BYTE PTR [0x10010]
    test al, al
    je poll
    mov eax, 1
    xor ebx, ebx
    int 0x80
''')
    checkpoint = work / "checkpoint.c"
    checkpoint.write_text('''
#include "rt.h"
void rn_thread_checkpoint(Ctx *c) {
    static unsigned calls;
    if (++calls == 8) st(c, 0x10010, 1, 1);
}
''')
    subprocess.run(["as", "--32", str(source), "-o", str(work / "spin.o")], check=True)
    subprocess.run(["ld", "-m", "elf_i386", "-o", str(work / "spin"), str(work / "spin.o")], check=True)
    subprocess.run([str(build / "flatlift"), "--recomp", str(work / "spin"), "-o", str(work / "gen")], check=True)
    sources = sorted((work / "gen").glob("*.c"))
    subprocess.run(["cc", "-O2", "-I" + str(root / "runtime"), "-I" + str(work / "gen"),
                    *map(str, sources), str(checkpoint), str(build / "libflatlift_rt.a"),
                    "-lm", "-o", str(work / "lifted")], check=True)
    subprocess.run([str(work / "lifted"), str(work / "spin")], check=True, timeout=5)
