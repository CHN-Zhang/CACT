"""Deterministic differential test against GCC, run from the project root."""
import random
import subprocess as sp
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

compiler = Path(sys.argv[1]).resolve()
io = Path("test/libcactio.c").resolve()
rng = random.Random(3103)
names = list("abcdefghij")
functions = ["int calls;", "int bump(int x){calls=calls+1;return x+1;}"]
for n in range(80):
    initial = ",".join(f"{v}={rng.randrange(1, 42)}" for v in names)
    body = [f"int f{n}(int k){{int {initial};int t=0;while(t<k){{t=t+1;"]
    for _ in range(12):
        x, y, z = rng.sample(names, 3)
        body.append(rng.choice([
            f"{x}=({y}+{z})%191;",
            f"if({y}<{z}) {x}={y}+t; else {x}={z}-t;",
            f"{x}=bump({z});{x}={y}-1;",
            f"if({z}==t) continue;",
            f"if({x}>{y} && {z}<t) break;",
            f"{x}=({x}*3+{z})%211;",
            f"{x}={y}+{z};{z}={y}+{z};{x}={x}%97;{z}={z}%101;",
        ]))
    body.append("} return " + "+".join(names) + ";}")
    functions.append("\n".join(body))
functions.append("int main(){" + "".join(f"print_int(f{n}(9));" for n in range(80)) +
                 "print_int(calls);return 0;}")
with TemporaryDirectory() as d:
    def run(*args):
        return sp.run(args, cwd=d, check=True, capture_output=True, timeout=60).stdout
    Path(d, "stress.cact").write_text("\n".join(functions))
    run("gcc", "-fsanitize=undefined", "-fno-sanitize-recover=all", "-x", "c", "-include", io,
        "stress.cact", "-o", "ref")
    ref = run("./ref")
    for level in range(3):
        run(compiler, f"-O{level}", "stress.cact")
        run("riscv64-linux-gnu-gcc", "-static", "stress.s", io, "-o", "prog")
        assert run("qemu-riscv64", "./prog") == ref
        print(f"O{level}: 80 function results and global call count match GCC")
