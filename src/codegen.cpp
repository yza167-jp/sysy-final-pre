#include "codegen.h"

#include <cassert>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef KOOPA_NOT_AVAILABLE

#include "koopa.h"

using namespace std;

static ostream *asm_os = nullptr;

// 每个非 unit 类型的指令/alloc 的栈偏移
static unordered_map<koopa_raw_value_t, int> offset_map;

// 每个函数的栈信息
struct FuncInfo {
  int total_stack = 0;  // S' (aligned)
  int ra_off = 0;       // ra 保存位置
  bool has_call = false;
  int max_call_args = 0;
};
static unordered_map<koopa_raw_function_t, FuncInfo> func_info;

// ============================================================
// Type size calculation
// ============================================================

static int TypeSize(koopa_raw_type_t ty) {
  switch (ty->tag) {
    case KOOPA_RTT_INT32:
      return 4;
    case KOOPA_RTT_POINTER:
      return 4;
    case KOOPA_RTT_ARRAY:
      return static_cast<int>(ty->data.array.len) * TypeSize(ty->data.array.base);
    case KOOPA_RTT_UNIT:
    case KOOPA_RTT_FUNCTION:
      return 0;
    default:
      return 0;
  }
}

// ============================================================
// Pass 1: 分配栈偏移 & 收集函数信息
// ============================================================

static void AnalyzeFunc(koopa_raw_function_t func, FuncInfo &info) {
  // 第一遍: 扫描, 计算 max_call_args 和 has_call
  int max_args = 0;
  for (size_t j = 0; j < func->bbs.len; ++j) {
    assert(func->bbs.kind == KOOPA_RSIK_BASIC_BLOCK);
    auto bb = reinterpret_cast<koopa_raw_basic_block_t>(func->bbs.buffer[j]);
    for (size_t k = 0; k < bb->insts.len; ++k) {
      assert(bb->insts.kind == KOOPA_RSIK_VALUE);
      auto val = reinterpret_cast<koopa_raw_value_t>(bb->insts.buffer[k]);
      if (val->kind.tag == KOOPA_RVT_CALL) {
        info.has_call = true;
        auto &call = val->kind.data.call;
        int nargs = static_cast<int>(call.args.len);
        if (nargs > max_args) max_args = nargs;
      }
    }
  }

  info.max_call_args = max_args;
  int A = (max_args > 8) ? (max_args - 8) * 4 : 0;

  // 第二遍: 分配偏移 (从 A 开始, 参数区在 sp+0)
  // 先分配函数参数的栈空间
  int offset = A;
  for (size_t p = 0; p < func->params.len; ++p) {
    assert(func->params.kind == KOOPA_RSIK_VALUE);
    auto param = reinterpret_cast<koopa_raw_value_t>(func->params.buffer[p]);
    offset_map[param] = offset;
    offset += 4;
  }
  for (size_t j = 0; j < func->bbs.len; ++j) {
    assert(func->bbs.kind == KOOPA_RSIK_BASIC_BLOCK);
    auto bb = reinterpret_cast<koopa_raw_basic_block_t>(func->bbs.buffer[j]);
    for (size_t k = 0; k < bb->insts.len; ++k) {
      assert(bb->insts.kind == KOOPA_RSIK_VALUE);
      auto val = reinterpret_cast<koopa_raw_value_t>(bb->insts.buffer[k]);
      if (val->ty->tag != KOOPA_RTT_UNIT) {
        offset_map[val] = offset;
        if (val->kind.tag == KOOPA_RVT_ALLOC) {
          // Alloc: allocate space for the pointed-to type (array etc.)
          offset += TypeSize(val->ty->data.pointer.base);
        } else {
          offset += TypeSize(val->ty);
        }
      }
    }
  }

  int S = offset - A;
  int R = info.has_call ? 4 : 0;
  info.ra_off = S + A;
  info.total_stack = (info.ra_off + R + 15) & ~15;
}

static void AssignOffsets(const koopa_raw_program_t &raw) {
  for (size_t i = 0; i < raw.funcs.len; ++i) {
    assert(raw.funcs.kind == KOOPA_RSIK_FUNCTION);
    auto func = reinterpret_cast<koopa_raw_function_t>(raw.funcs.buffer[i]);
    if (func->bbs.len == 0) continue;
    FuncInfo info;
    AnalyzeFunc(func, info);
    func_info[func] = info;
  }
}

// ============================================================
// Helpers
// ============================================================

static bool FitsImm12(int imm) {
  return imm >= -2048 && imm <= 2047;
}

static void EmitAddSp(int delta) {
  if (delta == 0) return;
  if (FitsImm12(delta)) {
    *asm_os << "  addi sp, sp, " << delta << "\n";
  } else {
    *asm_os << "  li t0, " << delta << "\n"
            << "  add sp, sp, t0\n";
  }
}

static void EmitLoadStack(const string &reg, int off) {
  if (FitsImm12(off)) {
    *asm_os << "  lw " << reg << ", " << off << "(sp)\n";
  } else {
    *asm_os << "  li t2, " << off << "\n"
            << "  add t2, sp, t2\n"
            << "  lw " << reg << ", 0(t2)\n";
  }
}

static void EmitStoreStack(const string &reg, int off) {
  if (FitsImm12(off)) {
    *asm_os << "  sw " << reg << ", " << off << "(sp)\n";
  } else {
    *asm_os << "  li t2, " << off << "\n"
            << "  add t2, sp, t2\n"
            << "  sw " << reg << ", 0(t2)\n";
  }
}

// 将值加载到指定寄存器 (返回地址或指针)
static string LoadValue(koopa_raw_value_t val, const string &reg) {
  if (val->kind.tag == KOOPA_RVT_INTEGER) {
    *asm_os << "  li " << reg << ", " << val->kind.data.integer.value << "\n";
    return reg;
  }
  // Alloc values: the value IS sp+offset (pointer to allocated space)
  if (val->kind.tag == KOOPA_RVT_ALLOC) {
    int off = offset_map.at(val);
    if (FitsImm12(off)) {
      *asm_os << "  addi " << reg << ", sp, " << off << "\n";
    } else {
      *asm_os << "  li " << reg << ", " << off << "\n"
              << "  add " << reg << ", sp, " << reg << "\n";
    }
    return reg;
  }
  auto it = offset_map.find(val);
  if (it == offset_map.end()) {
    // 全局变量: 加载地址
    *asm_os << "  la " << reg << ", " << (val->name + 1) << "\n";
    return reg;
  }
  EmitLoadStack(reg, it->second);
  return reg;
}

// 将值加载为数值 (全局变量需额外 lw)
static string LoadValueInt(koopa_raw_value_t val, const string &reg) {
  if (val->kind.tag == KOOPA_RVT_INTEGER) {
    *asm_os << "  li " << reg << ", " << val->kind.data.integer.value << "\n";
    return reg;
  }
  auto it = offset_map.find(val);
  if (it == offset_map.end()) {
    // 全局变量
    *asm_os << "  la " << reg << ", " << (val->name + 1) << "\n"
            << "  lw " << reg << ", 0(" << reg << ")\n";
    return reg;
  }
  EmitLoadStack(reg, it->second);
  return reg;
}

static void EmitBinaryOp(const string &rd, koopa_raw_binary_op_t op,
                          const string &rs1, const string &rs2) {
  switch (op) {
    case KOOPA_RBO_ADD:
      *asm_os << "  add " << rd << ", " << rs1 << ", " << rs2 << "\n"; break;
    case KOOPA_RBO_SUB:
      *asm_os << "  sub " << rd << ", " << rs1 << ", " << rs2 << "\n"; break;
    case KOOPA_RBO_MUL:
      *asm_os << "  mul " << rd << ", " << rs1 << ", " << rs2 << "\n"; break;
    case KOOPA_RBO_DIV:
      *asm_os << "  div " << rd << ", " << rs1 << ", " << rs2 << "\n"; break;
    case KOOPA_RBO_MOD:
      *asm_os << "  rem " << rd << ", " << rs1 << ", " << rs2 << "\n"; break;
    case KOOPA_RBO_AND:
      *asm_os << "  and " << rd << ", " << rs1 << ", " << rs2 << "\n"; break;
    case KOOPA_RBO_OR:
      *asm_os << "  or " << rd << ", " << rs1 << ", " << rs2 << "\n"; break;
    case KOOPA_RBO_EQ:
      *asm_os << "  xor " << rd << ", " << rs1 << ", " << rs2 << "\n"
              << "  seqz " << rd << ", " << rd << "\n"; break;
    case KOOPA_RBO_NOT_EQ:
      *asm_os << "  xor " << rd << ", " << rs1 << ", " << rs2 << "\n"
              << "  snez " << rd << ", " << rd << "\n"; break;
    case KOOPA_RBO_LT:
      *asm_os << "  slt " << rd << ", " << rs1 << ", " << rs2 << "\n"; break;
    case KOOPA_RBO_GT:
      *asm_os << "  slt " << rd << ", " << rs2 << ", " << rs1 << "\n"; break;
    case KOOPA_RBO_LE:
      *asm_os << "  slt " << rd << ", " << rs2 << ", " << rs1 << "\n"
              << "  seqz " << rd << ", " << rd << "\n"; break;
    case KOOPA_RBO_GE:
      *asm_os << "  slt " << rd << ", " << rs1 << ", " << rs2 << "\n"
              << "  seqz " << rd << ", " << rd << "\n"; break;
    default: assert(false);
  }
}

// 计算指针偏移: result_reg = base_addr + index * elem_size
// base_reg contains the base address (integer)
// index_val provides the index value
static void EmitPtrOffset(const string &result_reg,
                          const string &base_reg,
                          koopa_raw_value_t index_val,
                          int elem_size) {
  // Load index
  string idx_reg;
  if (index_val->kind.tag == KOOPA_RVT_INTEGER) {
    int idx = index_val->kind.data.integer.value;
    if (idx == 0) {
      // index is 0, just copy base
      *asm_os << "  mv " << result_reg << ", " << base_reg << "\n";
      return;
    }
    // Multiply index by elem_size
    int offset = idx * elem_size;
    if (FitsImm12(offset)) {
      *asm_os << "  addi " << result_reg << ", " << base_reg << ", " << offset << "\n";
    } else {
      *asm_os << "  li t1, " << offset << "\n"
              << "  add " << result_reg << ", " << base_reg << ", t1\n";
    }
    return;
  }
  idx_reg = LoadValueInt(index_val, "t1");

  // result = base + idx * elem_size
  if (elem_size == 1) {
    *asm_os << "  add " << result_reg << ", " << base_reg << ", " << idx_reg << "\n";
  } else if ((elem_size & (elem_size - 1)) == 0) {
    // Power of 2: use shift
    int shift = 0;
    int s = elem_size;
    while (s >>= 1) shift++;
    *asm_os << "  slli t1, " << idx_reg << ", " << shift << "\n";
    *asm_os << "  add " << result_reg << ", " << base_reg << ", t1\n";
  } else {
    *asm_os << "  li t2, " << elem_size << "\n"
            << "  mul t1, " << idx_reg << ", t2\n"
            << "  add " << result_reg << ", " << base_reg << ", t1\n";
  }
}

// ============================================================
// Pass 2: 生成代码
// ============================================================

static void ProcessValue(koopa_raw_value_t val, const FuncInfo &info) {
  const auto &kind = val->kind;
  switch (kind.tag) {
    case KOOPA_RVT_ALLOC:
      break;

    case KOOPA_RVT_STORE: {
      auto &st = kind.data.store;
      string val_reg = LoadValueInt(st.value, "t0");
      // Get the destination address (for allocs: sp+offset, for ptrs: loaded pointer)
      string dst_addr = LoadValue(st.dest, "t1");
      *asm_os << "  sw " << val_reg << ", 0(" << dst_addr << ")\n";
      break;
    }

    case KOOPA_RVT_LOAD: {
      auto &ld = kind.data.load;
      // Get the address of the source, then dereference
      string addr = LoadValue(ld.src, "t0");
      *asm_os << "  lw t0, 0(" << addr << ")\n";
      int my_off = offset_map.at(val);
      EmitStoreStack("t0", my_off);
      break;
    }

    case KOOPA_RVT_GET_ELEM_PTR:
    case KOOPA_RVT_GET_PTR: {
      koopa_raw_value_t src;
      koopa_raw_value_t index_val;
      if (kind.tag == KOOPA_RVT_GET_ELEM_PTR) {
        src = kind.data.get_elem_ptr.src;
        index_val = kind.data.get_elem_ptr.index;
      } else {
        src = kind.data.get_ptr.src;
        index_val = kind.data.get_ptr.index;
      }

      // Load base address
      string base_reg = LoadValue(src, "t0");

      // Compute element size
      // For getelemptr on *[T, N]: elem_size = sizeof(T)
      // For getptr on *T: elem_size = sizeof(T)
      koopa_raw_type_t src_ty = src->ty;
      assert(src_ty->tag == KOOPA_RTT_POINTER);
      koopa_raw_type_t inner = src_ty->data.pointer.base;
      int elem_size;
      if (kind.tag == KOOPA_RVT_GET_ELEM_PTR) {
        assert(inner->tag == KOOPA_RTT_ARRAY);
        elem_size = TypeSize(inner->data.array.base);
      } else {
        elem_size = TypeSize(inner);
      }

      // Compute offset
      EmitPtrOffset("t0", base_reg, index_val, elem_size);

      // Store result
      int my_off = offset_map.at(val);
      EmitStoreStack("t0", my_off);
      break;
    }

    case KOOPA_RVT_BINARY: {
      auto &bin = kind.data.binary;
      string lhs_reg = LoadValueInt(bin.lhs, "t0");
      string rhs_reg = LoadValueInt(bin.rhs, "t1");
      EmitBinaryOp("t0", bin.op, lhs_reg, rhs_reg);
      int my_off = offset_map.at(val);
      EmitStoreStack("t0", my_off);
      break;
    }

    case KOOPA_RVT_BRANCH: {
      auto &br = kind.data.branch;
      string cond_reg = LoadValueInt(br.cond, "t0");
      // Use short forward branch + far jump to support large functions
      // (bnez has ±4KB range, j has ±1MB)
      *asm_os << "  bnez " << cond_reg << ", 1f\n"
              << "  j " << (br.false_bb->name + 1) << "\n"
              << "1:\n"
              << "  j " << (br.true_bb->name + 1) << "\n";
      break;
    }

    case KOOPA_RVT_JUMP: {
      auto &jmp = kind.data.jump;
      *asm_os << "  j " << (jmp.target->name + 1) << "\n";
      break;
    }

    case KOOPA_RVT_CALL: {
      auto &call = kind.data.call;
      int nargs = static_cast<int>(call.args.len);

      for (int i = 0; i < nargs; ++i) {
        assert(call.args.kind == KOOPA_RSIK_VALUE);
        auto arg = reinterpret_cast<koopa_raw_value_t>(call.args.buffer[i]);
        if (i < 8) {
          string reg = "a" + to_string(i);
          string v = LoadValueInt(arg, reg);
          if (v != reg) *asm_os << "  mv " << reg << ", " << v << "\n";
        } else {
          string v = LoadValueInt(arg, "t0");
          EmitStoreStack(v, (i - 8) * 4);
        }
      }

      *asm_os << "  call " << (call.callee->name + 1) << "\n";

      if (val->ty->tag != KOOPA_RTT_UNIT) {
        int my_off = offset_map.at(val);
        EmitStoreStack("a0", my_off);
      }
      break;
    }

    case KOOPA_RVT_RETURN: {
      auto ret_val = kind.data.ret.value;
      if (ret_val) {
        string val_reg = LoadValueInt(ret_val, "a0");
        if (val_reg != "a0")
          *asm_os << "  mv a0, " << val_reg << "\n";
      }
      if (info.has_call) {
        EmitLoadStack("ra", info.ra_off);
      }
      EmitAddSp(info.total_stack);
      *asm_os << "  ret\n";
      break;
    }

    default:
      break;
  }
}

static void GenerateFunc(koopa_raw_function_t func) {
  const char *name = func->name + 1;
  auto &info = func_info[func];

  *asm_os << "  .text\n"
          << "  .globl " << name << "\n"
          << name << ":\n";
  EmitAddSp(-info.total_stack);

  if (info.has_call) {
    EmitStoreStack("ra", info.ra_off);
  }

  // 处理形参: 存入 alloc 空间
  for (size_t i = 0; i < func->params.len; ++i) {
    assert(func->params.kind == KOOPA_RSIK_VALUE);
    auto param = reinterpret_cast<koopa_raw_value_t>(func->params.buffer[i]);
    int param_off = offset_map.at(param);
    if (i < 8) {
      EmitStoreStack("a" + to_string(i), param_off);
    } else {
      int caller_off = info.total_stack + (static_cast<int>(i) - 8) * 4;
      EmitLoadStack("t0", caller_off);
      EmitStoreStack("t0", param_off);
    }
  }

  for (size_t j = 0; j < func->bbs.len; ++j) {
    assert(func->bbs.kind == KOOPA_RSIK_BASIC_BLOCK);
    auto bb = reinterpret_cast<koopa_raw_basic_block_t>(func->bbs.buffer[j]);
    if (j != 0) {
      *asm_os << bb->name + 1 << ":\n";
    }
    for (size_t k = 0; k < bb->insts.len; ++k) {
      assert(bb->insts.kind == KOOPA_RSIK_VALUE);
      auto val = reinterpret_cast<koopa_raw_value_t>(bb->insts.buffer[k]);
      ProcessValue(val, info);
    }
  }
}

// ============================================================
// 全局变量
// ============================================================

static void EmitGlobalAggregate(koopa_raw_value_t val) {
  if (val->kind.tag == KOOPA_RVT_ZERO_INIT) {
    *asm_os << "  .zero " << TypeSize(val->ty) << "\n";
  } else if (val->kind.tag == KOOPA_RVT_INTEGER) {
    *asm_os << "  .word " << val->kind.data.integer.value << "\n";
  } else if (val->kind.tag == KOOPA_RVT_AGGREGATE) {
    auto &agg = val->kind.data.aggregate;
    for (size_t i = 0; i < agg.elems.len; ++i) {
      assert(agg.elems.kind == KOOPA_RSIK_VALUE);
      auto elem = reinterpret_cast<koopa_raw_value_t>(agg.elems.buffer[i]);
      EmitGlobalAggregate(elem);
    }
  }
}

static void EmitGlobalVars(const koopa_raw_program_t &raw) {
  bool has_data = false;
  for (size_t i = 0; i < raw.values.len; ++i) {
    assert(raw.values.kind == KOOPA_RSIK_VALUE);
    auto val = reinterpret_cast<koopa_raw_value_t>(raw.values.buffer[i]);
    if (val->kind.tag != KOOPA_RVT_GLOBAL_ALLOC) continue;
    if (!has_data) {
      *asm_os << "\n  .data\n";
      has_data = true;
    }
    auto &ga = val->kind.data.global_alloc;
    *asm_os << "  .globl " << (val->name + 1) << "\n"
            << (val->name + 1) << ":\n";
    EmitGlobalAggregate(ga.init);
  }
}

// ============================================================
// 入口
// ============================================================

void GenerateRiscv(const string &ir, ostream &os) {
  asm_os = &os;
  offset_map.clear();
  func_info.clear();

  koopa_program_t program;
  koopa_error_code_t ret = koopa_parse_from_string(ir.c_str(), &program);
  assert(ret == KOOPA_EC_SUCCESS);

  koopa_raw_program_builder_t builder = koopa_new_raw_program_builder();
  koopa_raw_program_t raw = koopa_build_raw_program(builder, program);

  // Pass 1
  AssignOffsets(raw);

  // 全局变量
  EmitGlobalVars(raw);

  // Pass 2
  bool first = true;
  for (size_t i = 0; i < raw.funcs.len; ++i) {
    assert(raw.funcs.kind == KOOPA_RSIK_FUNCTION);
    auto func = reinterpret_cast<koopa_raw_function_t>(raw.funcs.buffer[i]);
    if (func->bbs.len == 0) continue;
    if (!first) *asm_os << "\n";
    first = false;
    GenerateFunc(func);
  }

  koopa_delete_program(program);
  koopa_delete_raw_program_builder(builder);
}

#else  // KOOPA_NOT_AVAILABLE

void GenerateRiscv(const std::string &ir, std::ostream &os) {
  (void)ir;
  os << "Error: RISC-V code generation is only available in Docker environment."
     << std::endl;
}

#endif  // KOOPA_NOT_AVAILABLE
