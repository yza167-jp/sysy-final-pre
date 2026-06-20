# SysY 编译器 - Final Pre (带自选中端优化)

本目录是课程实践项目的 **final-pre** 快照，包含基础 SysY 编译器 + **自选中端优化实现**（对应 lec1 实践示例第二条 “侧重中端” + assignment6 中期构想）。

## 与原模板的关系

- `sysy-cmake-template/` 保持**完全不变**（作为纯基础版本的参考/备份）。
- 本 `sysy-final-pre/` 是新建的独立 git 仓库：
  - 初始状态：从 `sysy-cmake-template/` 干净拷贝的编译器代码（CMakeLists.txt + src/ + include/）。
  - 随后在此基础上新增了中端优化，作为“自选增加实现”。

## 自选中端优化内容（侧重中端）

根据 lec1 课程简介中的自选示例：

> 侧重中端：为基于Transformer的机器学习模型设计中间表示，要能够体现其中的重要模式，如张量算子等，并在中间表示上实现优化

以及 assignment6（中期项目设想）中的计划，我们在标准 SysY → Koopa IR 流程的**中端**增加了以下实用优化 pass（在 IR 生成阶段实现，效果等价于 mid-end optimization）：

1. **常量折叠 (Constant Folding)**
   - 在表达式生成 Koopa IR 时，如果操作数为编译期常量（数字字面或已折叠结果），直接在编译期求值，返回字面值，不生成算术指令（如 `add`、`mul` 等）。
   - 覆盖算术、比较、一元运算。
   - 效果：含大量常量表达式的代码生成的 Koopa IR 指令数量显著减少。

2. **条件分支简化 + 死路径消除 (Branch Simplification + Dead Branch DCE)**
   - 在 `if` / `while` 生成时，如果条件表达式折叠为纯数字常量（0 / 非0）：
     - 静态决定只生成“被选中”的分支代码。
     - **完全不调用死分支的 DumpIR**，死分支（包括其中所有嵌套语句、计算）**从最终 Koopa IR 中彻底消失**。
   - 使用 `jump` 正确连接控制流，保证 IR 合法。
   - `while(false)` / `if(0)` 等整段被消除。
   - 同时保留原有控制流返回标记传播逻辑。

3. **简单死代码消除 (Simple DCE)**
   - AST 生成期会跳过没有副作用、结果也被丢弃的表达式语句，例如 `x + 1;`、`1 && 0;`。
   - Koopa IR 文本生成后，会迭代删除未被使用的无副作用 SSA 指令，例如未使用的 `add`、`load`、`getelemptr`、`alloc` 等。
   - 这一轮 DCE 保守保留 `call`、`store`、`br`、`jump`、`ret`，避免误删函数调用、内存写入和控制流副作用。
   - 与常量分支简化结合后，常量死分支和普通未使用纯计算都能从最终 Koopa IR 中消失。

4. **稀疏条件常量广播 (Sparse Conditional Constant Propagation-like Pass)**
   - Koopa IR 文本生成后，按基本块做轻量数据流分析，只在可达路径上传播确定的常量。
   - 支持 SSA 临时值和标量局部变量（`alloc i32` + `store/load`）的常量传播。
   - 当 `br` 条件可确定时改写为 `jump`，并删除不可达基本块；不同路径汇合时只有常量一致才继续保留，否则退化为未知。
   - 保守边界：不跟踪数组、指针、全局变量和函数间常量；遇到函数调用会清空已知内存常量；死存储清理由下一轮独立 DCE 处理。

5. **扩展 DCE：局部标量死存储清理 (Extended Local Scalar DCE)**
   - 在 SCCP 和第一轮文本 DCE 之后，扫描函数内的局部 `alloc i32`。
   - 若某个局部槽只作为 `store` 目标出现，从未被 `load`，也没有传参、取地址、数组访问或其他逃逸用法，则删除该 `alloc` 以及写入它的 `store`。
   - 若死写入右侧包含 `call`，只删除 `store`，保留调用产生的 SSA 指令，避免改变输入输出等可见副作用。
   - 保守边界：不处理数组、全局变量、指针别名、函数间分析，也不删除存在真实读取或循环/分支汇合不确定读取的内存槽。

这些优化在 **AST → Koopa IR 翻译阶段**和**生成后 Koopa 文本分析/清理阶段**自然生效：
- `-koopa` 模式直接输出已优化的 Koopa 文本。
- `-riscv` 模式将优化后的 IR 字符串传入 libkoopa + RISC-V 生成器。

## 构建与使用（与模板一致）

```sh
cd sysy-final-pre
cmake -DCMAKE_BUILD_TYPE=Debug -B build
cmake --build build -j
```

本机如果 `/usr/bin/bison` 版本过旧，可显式指定 Homebrew Bison：

```sh
cmake -DCMAKE_BUILD_TYPE=Debug -DBISON_EXECUTABLE=/opt/homebrew/opt/bison/bin/bison -B build
cmake --build build -j
```

生成的可执行文件：`build/compiler`

使用方式（课程标准）：
- `./build/compiler -koopa input.sy -o output.koopa`
- `./build/compiler -riscv input.sy -o output.s`

在有 libkoopa 的课程环境中（CDE / Docker）完整支持 `-riscv`；无 koopa 库时 `-koopa` 仍可用。

## 测试与复现

推荐先运行本机一键测试：

```sh
cd sysy-final-pre
./tools/run_optimization_tests.py
```

如果目录结构不同，可以显式指定基础版本和当前版本源码目录：

```sh
./tools/run_optimization_tests.py \
  --before-source-dir /path/to/sysy-cmake-template \
  --after-source-dir /path/to/sysy-final-pre
```

该脚本会构建基础版本和当前版本，检查 14 个优化样例是否都能生成 Koopa IR，验证 `EXPECT_AFTER` / `EXPECT_AFTER_NOT` 注释，重新统计 before/after Koopa 指令数并和 `docs/optimization-results.csv` 对比。本机无 libkoopa 时会自动跳过 RISC-V 检查。

如需使用课程 Docker 环境验证后端路径：

```sh
./tools/run_optimization_tests.py --docker
```

Docker 模式同样支持自定义源码路径和镜像名，例如：

```sh
./tools/run_optimization_tests.py --docker \
  --docker-image maxxing/compiler-dev:latest \
  --before-source-dir /path/to/sysy-cmake-template \
  --after-source-dir /path/to/sysy-final-pre
```

默认镜像为 `maxxing/compiler-dev:latest`。Docker 模式会在容器内重新构建两个编译器，生成全部样例的 RISC-V 汇编，并对带 `EXPECT_EXIT` 注释的无输入样例用 `qemu-riscv32-static` 检查返回码。

## 自选实现说明（用于报告/答辩）

- **对应 lec1 实践要求**：课程实践 40% + 自选题目（可侧重中端高级特性）。
- **对应 assignment6**：中期“基于 SysY 的简单优化编译器”设想中的中端部分（常量折叠、条件分支简化、简单死代码消除），并在 final-pre 后继续扩展了稀疏条件常量广播和保守局部标量死存储清理。
- **为什么放在这里**：Koopa IR 是本编译器的中端表示。我们在生成/处理这个 IR 的过程中增加了优化，体现了“在中间表示上实现优化”。
- **效果验证**：
  - 已在 `tests/optimization/` 中补充 14 个展示样例：原有 6 个覆盖常量折叠/分支/DCE，新增 8 个覆盖稀疏条件常量广播。
  - 另在 `tests/dce-extension/` 中补充 8 个扩展 DCE 专项样例，覆盖可删除的死标量写入和必须保守保留的读取/汇合/循环边界。
  - 使用 `tools/check_optimization_expectations.py` 检查样例注释中的 `EXPECT_*` / `DCE_EXPECT_*` 关键 IR 期望，使用 `tools/measure_koopa_instrs.py` 对比 `sysy-cmake-template` 与本仓库优化后 `-koopa` 输出。
  - 当前真实统计结果记录在 `docs/optimization-results.md` / `docs/optimization-results.csv`：14 个优化展示样例合计 Koopa IR 指令数 `158 -> 54`，减少约 `66%`；`docs/dce-extension-results.csv` 中 8 个扩展 DCE 样例合计 `60 -> 38`，减少约 `37%`。

## 文件结构（关键）

```
sysy-final-pre/
├── CMakeLists.txt
├── README.md          # 本文件
├── docs/
│   ├── optimization-results.md   # 真实统计口径和结果
│   ├── optimization-results.csv
│   ├── dce-extension-results.csv
│   ├── dce-extension-test-plan.md # 扩展 DCE 样例设计与验证
│   └── sccp-development-plan.md   # 稀疏条件常量广播实现计划与边界
├── include/
│   └── koopa.h
├── src/
│   ├── ast.h          # 主要改动：表达式折叠 + if/while 分支简化
│   ├── codegen.cpp    # RISC-V 生成（使用 libkoopa raw program）
│   ├── codegen.h
│   ├── main.cpp       # 生成后 SCCP-like pass + 扩展局部标量 DCE + 保守 SSA DCE 调用点
│   ├── sysy.l
│   └── sysy.y
├── tests/
│   ├── optimization/  # 14 个展示样例
│   └── dce-extension/ # 8 个扩展 DCE 专项样例
├── tools/
│   ├── check_optimization_expectations.py
│   ├── measure_koopa_instrs.py
│   └── run_optimization_tests.py
└── .gitignore
```

（build/ 生成物忽略）

## 注意事项

- 本目录有独立 git 历史，便于展示“基础 + 自选新增”的演进。
- 原始 `sysy-cmake-template/` 保持原样（无任何自选改动）。
- 后续如需继续添加更多中端 pass（e.g. copy propagation、循环不变式外提、或更完整的别名/内存 DCE），可在此基础上继续迭代。
- 学术诚信：所有新增代码为针对课程自选要求的原创实现，报告中需如实说明参考的课程资料和自己设计。
