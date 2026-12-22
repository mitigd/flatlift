"""Embed the bundled menu font so installed games need no asset search path."""
from pathlib import Path
import sys

data = Path(sys.argv[1]).read_bytes()
with Path(sys.argv[2]).open("w") as out:
    out.write("#include <cstddef>\nnamespace FlMenuFont {\nextern const unsigned char data[] = {\n")
    for offset in range(0, len(data), 32):
        out.write(",".join(str(b) for b in data[offset : offset + 32]) + ",\n")
    out.write("};\nextern const size_t size = sizeof(data);\n}\n")
