"""Build the three course benchmarks and collect pk -s instructions."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parent
compiler = Path(sys.argv[1]).resolve()
cc = os.getenv("RVCC", "riscv64-unknown-elf-gcc")
spike = os.getenv("SPIKE", "spike")
pk = os.getenv("PK", "pk")
print("case,input,O0,O1,O2")
with tempfile.TemporaryDirectory() as folder:
    tmp = Path(folder)
    for name, data in [("fib_subseq", "50"), ("matrix", "32 32 32 16"), ("tim_sort", "99")]:
        source = root/"samples_codegen"/(name + ".cact")
        counts = []
        for opt in range(3):
            asm, exe = tmp/"bench.s", tmp/"bench"
            subprocess.run([compiler, f"-O{opt}", source, "-o", asm], check=True)
            subprocess.run([cc, "-static", asm, root/"libcactio.c", "-o", exe], check=True)
            p = subprocess.run([spike, pk, "-s", exe], input=data+"\n", text=True,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
            match = re.search(r"(\d+) instructions", p.stdout)
            if p.returncode or not match:
                raise RuntimeError(p.stdout)
            counts.append(match[1])
        print(",".join([name, data] + counts), flush=True)
