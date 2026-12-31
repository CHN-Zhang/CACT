# CACT 编译器实验

基于课程 CACT 框架和 ANTLR 4.13.1，实现词法、语法与语义分析，并提供自定义文本 IR 和解释器。

## 实验进度

| 阶段 | 内容 | 状态 |
| --- | --- | --- |
| PR001 | 词法与语法分析、错误处理 | 已实现 |
| PR002 | 作用域、类型和函数检查、IR 生成与解释执行 | 已在本地实现并测试 |
| PR003 | RV64 汇编生成、局部优化、临时值寄存器分配 | 已实现 |

## 环境要求

- Linux，或 Windows 下的 WSL
- 支持 C++17 的编译器
- CMake 3.16 及以上版本
- Java 11 及以上版本
- Python 3，用于运行测试
- GCC，用于解释执行结果的对照测试

ANTLR 生成器和 C++ runtime 已包含在 `deps/` 中。CMake 自动生成分析器，无需修改生成的 C++ 文件。

## 构建

在仓库根目录执行以下命令。

```bash
cmake -S . -B build
cmake --build build -j 4
```

生成的主要程序是 `build/compiler` 和 `build/interpreter`。

## 使用方法

### 检查源码

默认检查词法、语法和语义，通过后在当前目录生成同名 .s 文件。

```bash
./build/compiler test/samples_semantic/00_true_use_after_decl.cact
echo $?
```

仅检查 PR001 的词法与语法时，添加 `--syntax-only`。

```bash
./build/compiler test/samples_lex_and_syntax/00_true_main.cact --syntax-only
```

编译器的退出状态如下。

| 状态 | 含义 |
| --- | --- |
| 0 | 检查通过或输出成功 |
| 1 | 词法、语法或语义错误 |
| 2 | 参数、文件或其他处理异常 |

错误诊断输出到标准错误，分析错误带有行号和列号。

### 生成和运行 IR

```bash
./build/compiler test/samples_interpreter/1-return.c -emit-IR -o demo.ir
./build/interpreter demo.ir
echo $?  # 83，对应该样例 main 的返回值
```

省略 `-o demo.ir` 时，IR 输出到标准输出。参数顺序为源文件、`-emit-IR`、可选的 `-o` 和文件名。

解释器从标准输入读取程序所需的数据，向标准输出写入程序输出。正常执行时，其退出状态对应 CACT 的 `main` 返回值，受操作系统进程退出状态范围约束。IR 格式或运行时错误会输出诊断并返回 2。

## PR001

支持关键字、标识符、数值与字符常量、注释、声明、多维数组、函数定义和调用，以及控制语句、算术和条件表达式。编译单元匹配 EOF，检查完整输入。赋值作为语句处理，不支持连续赋值。

当前文法已按 PR002 说明支持 `bool` 和 `double`，以及布尔字面量和逻辑运算。声明初值采用字面量或嵌套初始化列表。

## PR002

语义分析按源码顺序登记变量和函数。变量通过嵌套作用域查找，函数使用独立的命名空间。函数体分析前先登记函数签名，以支持递归调用。

检查范围包括同一作用域重复声明、未定义符号、操作数与赋值类型、常量赋值、数组初始化及形参维度、函数参数和返回值、布尔条件、循环控制语句，以及 `main` 签名。

IR 使用项目自定义的栈式文本格式，以 `cact-ir 1` 开头。`globals` 和 `func <名称> [形参槽位...]` 分别引入全局初始化段及函数段，段末使用 `end`。每行一条指令，操作数以空格分隔。

| 指令 | 用途 |
| --- | --- |
| `alloc`、`init` | 分配与初始化变量或数组 |
| `push`、`drop` | 常量入栈与丢弃结果 |
| `ref`、`index` | 取得变量或数组元素地址 |
| `load`、`store` | 读取和写入标量 |
| `unary`、`binary` | 一元与二元运算 |
| `label`、`jump`、`jz`、`jnz` | 跳转与短路求值 |
| `call`、`ret` | 函数调用与返回 |

解释器按值传递标量，按引用传递数组及切片，缺省数组元素补零。提供 int、float、double、bool、char 的 `get_` 和 `print_` 内置函数。

### 执行约定与限制

- IR 支持 LF 和 CRLF 换行。
- `get_char` 每次读取一个 ASCII 字符，包括空格和换行。数值输入后的分隔符保留给后续字符读取。`print_` 系列每次输出后换行。
- 浮点字面量支持次正规数，下溢按目标浮点类型舍入。浮点运算产生非有限值时报错。
- 运行时检查数组越界、除零、整数溢出和浮点溢出。
- 同时活动的用户函数调用最多为 512 层，包含 `main`。超出后返回错误状态 2。

## 测试

```bash
ctest --test-dir build --output-on-failure
```

课程原有的词法语法和语义测试也可以分别运行。

```bash
cd test
bash test_syntax.sh
bash test_semantic.sh
```

当前本地回归结果如下。

| 测试 | 结果 |
| --- | --- |
| 类型、符号表与函数表 | 通过 |
| PR001 公开、边界和命令行用例 | 27/27、64/64、3/3 |
| PR002 课程语义样例 | 39/39 |
| 课程解释执行样例 | 4/4，与 GCC 的输出和退出状态一致 |
| 补充 IR 测试 | 递归、数组切片、短路、数值边界、字符输入、CRLF 和运行时错误通过 |

未安装 GCC 时，对照脚本使用预设结果进行检查。现有 `test-results-local.json`、`test-results-cluster.json` 和 `TESTING.md` 保留了 PR001 阶段记录，当前 PR002 的验证以 CTest 中的测试为准。

## 项目结构

| 路径 | 内容 |
| --- | --- |
| `grammar/CACT.g4` | 词法与语法规则 |
| `src/main.cpp` | 编译器入口、文件与错误处理 |
| `src/semantic/` | 类型、符号表、函数表、语义检查与 IR 生成 |
| `src/interpreter.cpp` | 文本 IR 读取和解释执行 |
| `deps/` | ANTLR 生成器与 C++ runtime |
| `test/samples_lex_and_syntax/` | 课程词法语法样例 |
| `test/samples_semantic/` | 课程语义样例 |
| `test/samples_interpreter/` | 课程解释执行样例 |
| `test/test_pr001.py` | PR001 回归测试 |
| `test/test_pr002_semantic.py` | PR002 语义测试 |
| `test/test_pr002_ir.py` | IR 执行与 GCC 对照测试 |
| `report/main.tex`、`report/main.pdf` | PR001 报告 |
| `README.course.md` | 课程原始框架说明 |

`grammar/Hello.g4` 为课程入门示例。现有报告对应 PR001，PR002 报告需另行整理。

## PR003 后端

在项目根目录构建后执行以下命令。省略优化选项时使用 `-O0`，`-o` 可指定输出位置。

```bash
./build/compiler -O1 test/samples_codegen/fib_subseq.cact -o fib.s
riscv64-linux-gnu-gcc -static fib.s test/libcactio.c -o fib
echo 50 | qemu-riscv64 ./fib
python3 test/test_pr003.py ./build/compiler
```

- `-O0` 把表达式栈和局部变量放在当前栈帧中。整数和地址使用不同宽度，浮点计算采用单精度或双精度指令。
- `-O1` 构建基本块和控制流图，折叠整数与有限浮点常量，去掉恒等运算、冗余跳转和不可达块。利用版本号复用块内已赋给局部变量的二元表达式，结合活跃变量分析消除无效写入，同时保留右侧调用。
- `-O2` 在 O1 基础上以线性扫描为局部标量和标量参数分配 s7 到 s11，寄存器不足时优先保留循环内频繁访问的值。空闲寄存器可缓存全局数组基址。s1 到 s6 保存浅层临时值。相邻整数运算可直接使用分配后的寄存器。
- `-emit-IR` 仍输出 PR002 文本格式。后端单独接收有类型的函数签名。

后端为用户函数生成内部符号，保留 main 和内置 I/O 接口。请使用本版本的 test/libcactio.c，布尔输入支持 true、false、1、0。test/pr003_cases 包含符号冲突、布尔输入、循环活跃性相关边界测试。

Ubuntu 上安装 `gcc-riscv64-linux-gnu libc6-dev-riscv64-cross qemu-user` 后重新运行 CMake 即可启用 CTest 的 pr003_rv64。测试需要本机 GCC 生成性能程序的对照结果。功能样例的 .out 首行是加载器提示，最后一行是退出码，中间各行与标准输出逐行比较。

在课程环境中用 `python3 test/bench_spike.py ./build/compiler` 输出三档动态指令数。脚本默认调用 `riscv64-unknown-elf-gcc` 和 `spike pk -s`，可用环境变量 RVCC、SPIKE 和 PK 指定实际路径。不同 C 库、pk 版本和输入会改变总数。

### PR003 实验报告与验证数据

- [实验报告 PDF](report/PR003/main.pdf) 和 [LaTeX 源文件](report/PR003/main.tex)
- [集群功能测试明细](report/PR003/cluster.csv) 和 [Spike 动态指令数](report/PR003/spike.csv)

课程集群使用 G++ 11.4 构建编译器，并在独立目录使用自备的 RV64 工具和 Spike 执行测试。三个优化级别共通过 234 次验证，覆盖 71 个功能样例、3 个性能程序和 4 个扩展样例。另可在工程根目录运行 `python3 report/PR003/stress.py ./build/compiler`，使用本机 GCC、UBSan 和 QEMU 对照 80 个随机生成的函数。
