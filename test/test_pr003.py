"""Cross-link RV64 assembly and compare stdout and process exit status."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import subprocess as sp
import tempfile
import sys

root = Path(__file__).resolve().parent
compiler = Path(sys.argv[1]).resolve()
cc = "riscv64-linux-gnu-gcc"
bench = {"fib_subseq": "50", "matrix": "32 32 32 16", "tim_sort": "99"}


def check(case):
    with tempfile.TemporaryDirectory() as folder:
        wd = Path(folder)
        def run(*args, data="", check=True):
            return sp.run(args, cwd=wd, input=data, text=True, capture_output=True,
                          check=check, timeout=60)
        try:
            if case.stem in bench:
                data = bench[case.stem] + "\n"
                run("gcc", "-x", "c", "-include", root/"libcactio.c", case, "-o", "ref")
                ref = run("./ref", data=data)
                expected = ref.stdout.splitlines(), ref.returncode
            else:
                inp = case.with_suffix(".in")
                data = inp.read_text() if inp.exists() else ""
                lines = case.with_suffix(".out").read_text().splitlines()
                expected = lines[1:-1], int(lines[-1])
            for level in range(3):
                run(compiler, f"-O{level}", case)
                asm = wd/(case.stem + ".s")
                run(cc, "-static", asm, obj, "-o", "prog")
                got = run("qemu-riscv64", "./prog", data=data, check=False)
                actual = got.stdout.splitlines(), got.returncode
                if expected != actual:
                    return f"{case.name} O{level}: {str(expected)[:120]} vs {str(actual)[:120]} {got.stderr[:120]}"
        except sp.CalledProcessError as e:
            return f"{case.name}: {e.stderr[:300]}"
        except sp.TimeoutExpired:
            return f"{case.name}: timeout"


def check_optimization():
    """Check the expected transformations as well as their runtime results."""
    with tempfile.TemporaryDirectory() as folder:
        wd = Path(folder)
        src = wd/"probe.cact"
        src.write_text("""
int f(int x, int y){
    int a,b;
    a=x*y;
    b=x*y;
    return a+b;
}
int main(){
    int i=0;
    while(i<10) i=i+1;
    print_float(0.25f+0.5f);
    return f(i,2);
}
""")
        def assembly(*options):
            sp.run([compiler, *options, src], cwd=wd, check=True)
            return (wd/"probe.s").read_text()
        plain, one, two = [assembly(f"-O{i}") for i in range(3)]
        assert plain == assembly()
        assert plain.count("mulw ") == 2 and one.count("mulw ") == 1
        assert "fadd.s " in plain and "fadd.s " not in one
        assert "addiw s" in two
        assert "call .Lcact_f" in two


check_optimization()
with tempfile.TemporaryDirectory() as folder:
    obj = Path(folder)/"io.o"
    sp.run([cc, "-c", root/"libcactio.c", "-o", obj], check=True)
    with ThreadPoolExecutor(4) as pool:
        failed = 0
        for group in ["samples_codegen_functional", "samples_codegen", "pr003_cases"]:
            cases = sorted((root/group).glob("*.cact"))
            assert cases, group
            errors = list(filter(None, pool.map(check, cases)))
            print(*errors, sep="\n")
            print(group, len(cases)-len(errors), "/", len(cases), "at all three levels")
            failed += len(errors)
    sys.exit(bool(failed))
