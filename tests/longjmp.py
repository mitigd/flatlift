"""Execute a lifted CRT-style nonlocal jump through recursive native frames."""
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parent.parent
build = pathlib.Path(sys.argv[1]).resolve()
def run_case(work, source, error=None):
    work.mkdir()
    subprocess.run(["as", "--32", str(source), "-o", str(work / "guest.o")], check=True)
    subprocess.run(["ld", "-m", "elf_i386", "-o", str(work / "guest"), str(work / "guest.o")], check=True)
    subprocess.run([str(build / "flatlift"), "--recomp", str(work / "guest"), "-o", str(work / "gen")], check=True)
    sources = sorted((work / "gen").glob("*.c"))
    subprocess.run(["cc", "-O1", "-I" + str(root / "runtime"), "-I" + str(work / "gen"),
                    *map(str, sources), str(build / "libflatlift_rt.a"), "-lm", "-o", str(work / "lifted")], check=True)
    result = subprocess.run([str(work / "lifted"), str(work / "guest")], capture_output=True, text=True)
    if error:
        assert result.returncode != 0 and error in result.stderr, result.stderr
    else:
        result.check_returncode()

with tempfile.TemporaryDirectory(prefix="flatlift-longjmp-") as tmp:
    work = pathlib.Path(tmp)
    run_case(work / "recursive", root / "tests/longjmp32.S")
    damaged = work / "damaged.S"
    damaged.write_text('''
.intel_syntax noprefix
.section .text
.global _start
_start:
    call damaged
    mov eax, 1
    xor ebx, ebx
    int 0x80
damaged:
    inc DWORD PTR [esp]
    ret
''')
    run_case(work / "damaged", damaged, "return address changed")
    orphan = work / "orphan.S"
    orphan.write_text('''
.intel_syntax noprefix
.section .data
buffer: .space 20
    .long 0x123456
.section .text
.global _start
_start:
    mov edx, OFFSET FLAT:buffer
    mov DWORD PTR [edx+16], esp
    mov esp, DWORD PTR [edx+16]
    add esp, 4
    jmp DWORD PTR [edx+20]
''')
    run_case(work / "orphan", orphan, "no active longjmp continuation")
