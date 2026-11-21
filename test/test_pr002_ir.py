import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

compiler, interpreter = (Path(path).resolve() for path in sys.argv[1:])
fixtures = Path(__file__).resolve().parent / "samples_interpreter"
gcc = shutil.which("gcc") or shutil.which("cc")

def run(args, data=""):
    return subprocess.run(args, input=data, text=True, capture_output=True, timeout=15)

def expect(result, code, stdout):
    assert (result.returncode, result.stdout, result.stderr) == (code, stdout, ""), result

with tempfile.TemporaryDirectory() as directory:
    temp = Path(directory)
    ir = temp / "program.ir"
    for file, data, code, output in (
        ("1-return.c", "", 83, ""),
        ("8-controlflow.c", "", 0, "0\n"),
        ("11-comp.c", "30\n", 0, "6\n28\n"),
        ("12-intpi.c", "100\n", 0, "3.13158\n"),
    ):
        source = fixtures / file
        expect(run([compiler, source, "-emit-IR", "-o", ir]), 0, "")
        interpreted = run([interpreter, ir], data)
        if gcc:
            reference = temp / "reference.c"
            executable = temp / "reference"
            reference.write_text(
                "#include <stdbool.h>\n#include <stdio.h>\n"
                'void print_int(int x){printf("%d\\n",x);}\n'
                'void print_double(double x){printf("%g\\n",x);}\n'
                'int get_int(void){int x; scanf("%d",&x); return x;}\n'
                'double get_double(void){double x; scanf("%lf",&x); return x;}\n'
                + source.read_text(encoding="utf-8"), encoding="utf-8")
            subprocess.run([gcc, reference, "-o", executable], check=True)
            expected = run([executable], data)
            code, output = expected.returncode, expected.stdout
        expect(interpreted, code, output)
        print(f"{file}: output and exit status match" + (" GCC" if gcc else " fixture expectations"))

    source = temp / "edge.cact"
    source.write_text("""
int calls = 0;
bool called() { calls = calls + 1; return true; }
int factorial(int n) {
    if (n == 0) return 1;
    return n * factorial(n - 1);
}
void update(int a[]) { a[1] = factorial(4); }
int main() {
    int a[2][2] = {{1}, {}};
    update(a[1]);
    if (false && called()) return 1;
    if (true || called()) print_int(a[1][1]);
    return calls;
}
""", encoding="utf-8")
    emitted = run([compiler, source, "-emit-IR"])
    assert emitted.returncode == 0 and not emitted.stderr, emitted
    ir.write_text(emitted.stdout, encoding="utf-8")
    expect(run([interpreter, ir]), 0, "24\n")

    # Preserve numeric limits, IEEE signed zero and character stream semantics.
    for code, data, output in (
        ("int main(){double x=1e-310; if(x>0.0)return 0;else return 1;}", "", ""),
        ("int main(){float x=1e-40f; if(x>0.0f)return 0;else return 1;}", "", ""),
        ("int main(){double x=1e-310;print_double(-x);return 0;}", "", "-1e-310\n"),
        ("int main(){double x=0.0;print_double(-x);return 0;}", "", "-0\n"),
        ("int main(){float x=0.0f;print_float(-x);return 0;}", "", "-0\n"),
        ("int main(){print_double(-0.0);return 0;}", "", "-0\n"),
        ("int main(){print_int(-2147483648);print_int(-0x80000000);"
         "print_int(-020000000000);return 0;}", "", "-2147483648\n" * 3),
        ("int main(){char x;x=get_char();print_char(x);return 0;}", " \n", " \n"),
        ("int main(){char x;x=get_char();print_char(x);x=get_char();"
         "print_char(x);return 0;}", "ab\n", "a\nb\n"),
        ("int main(){int x;x=get_int();print_char(get_char());return 0;}", "1\n", "\n\n"),
    ):
        source.write_text(code, encoding="utf-8")
        expect(run([compiler, source, "-emit-IR", "-o", ir]), 0, "")
        expect(run([interpreter, ir], data), 0, output)

    for literal in ("2147483648", "-2147483649", "-0x80000001", "-020000000001",
                    "1e309", "3.5e38f"):
        source.write_text("int main(){" + literal + ";return 0;}", encoding="utf-8")
        result = run([compiler, source])
        assert result.returncode == 1 and "out of range" in result.stderr, result

    ir.write_bytes(b"cact-ir 1\r\nglobals\r\nend\r\nfunc main\r\n"
                   b"push int 0\r\nret 1\r\nend\r\n")
    expect(run([interpreter, ir]), 0, "")

    for code, message in (
        ("int main(){int a[1];return a[1];}", "array index out of bounds"),
        ("int main(){return 1/0;}", "division by zero"),
        ("int main(){return 2147483647+1;}", "integer overflow"),
        ("int main(){int x=-2147483648;return -x;}", "integer overflow"),
        ("int main(){float x=3.0e38f;print_float(x*x);return 0;}", "floating-point overflow"),
        ("int main(){double x=1e308;print_double(x*x);return 0;}", "floating-point overflow"),
    ):
        source.write_text(code, encoding="utf-8")
        expect(run([compiler, source, "-emit-IR", "-o", ir]), 0, "")
        result = run([interpreter, ir])
        assert result.returncode == 2 and message in result.stderr, result

    source.write_text("int f(int n){if(n==0)return 0;return f(n-1);}"
                      "int main(){return f(512);}", encoding="utf-8")
    expect(run([compiler, source, "-emit-IR", "-o", ir]), 0, "")
    result = run([interpreter, ir])
    assert result.returncode == 2 and "call depth limit exceeded" in result.stderr, result

    ir.write_text("cact-ir 1\nglobals\nend\nfunc main\njump 99\nend\n", encoding="utf-8")
    result = run([interpreter, ir])
    assert result.returncode == 2 and "unknown jump label" in result.stderr, result
