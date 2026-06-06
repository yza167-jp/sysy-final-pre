#pragma once

#include <cassert>
#include <cctype>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

// ============================================================
// Symbol table
// ============================================================

struct SymbolEntry {
  enum Kind { CONST, VAR, FUNC } kind;
  int const_val = 0;      // for CONST
  std::string ir_name;    // for VAR: the @name from alloc
  bool is_void = false;   // for FUNC: return type
  // Array support
  std::vector<int> dims;  // array dimensions, empty = scalar
  bool is_ptr = false;    // true for array params (pointer decay)
};

class SymbolTable {
 public:
  void enter_scope() {
    scopes_.push_back({});
  }

  void exit_scope() {
    scopes_.pop_back();
  }

  void insert(const std::string &name, SymbolEntry entry) {
    scopes_.back()[name] = std::move(entry);
  }

  SymbolEntry *lookup(const std::string &name) {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
      auto found = it->find(name);
      if (found != it->end()) return &found->second;
    }
    return nullptr;
  }

  std::string alloc_name(const std::string &ident) {
    (void)ident;
    return "%alloc_" + std::to_string(++alloc_counter_);
  }

  void add_pending_alloc(const std::string &s) { pending_allocs_ += s; }
  std::string take_pending_allocs() {
    std::string r = pending_allocs_;
    pending_allocs_.clear();
    return r;
  }

  struct LoopInfo { std::string entry_bb, end_bb; };
  void push_loop(const std::string &e, const std::string &d) {
    loops_.push_back({e, d});
  }
  void pop_loop() { loops_.pop_back(); }
  bool in_loop() const { return !loops_.empty(); }
  LoopInfo current_loop() const { return loops_.back(); }
  bool is_global() const { return scopes_.size() == 1; }

 private:
  std::vector<std::unordered_map<std::string, SymbolEntry>> scopes_;
  int alloc_counter_ = 0;
  std::string pending_allocs_;
  std::vector<LoopInfo> loops_;
};

// ============================================================
// Base AST
// ============================================================

class BaseAST {
 public:
  virtual ~BaseAST() = default;
  virtual void Dump() const = 0;
  virtual std::string DumpIR(std::ostream &os, int &counter,
                             SymbolTable &symtab) const = 0;
};

// ============================================================
// Expression AST
// ============================================================

enum class UnaryOp { POS, NEG, NOT };

enum class BinaryOp {
  ADD, SUB, MUL, DIV, MOD,
  LT, GT, LE, GE,
  EQ, NE,
  AND, OR
};

class ExpAST : public BaseAST {
 public:
  enum Kind { NUMBER, UNARY, BINARY, LVAL, CALL } kind;

  // NUMBER
  int number = 0;
  // UNARY
  UnaryOp uop = UnaryOp::POS;
  std::unique_ptr<BaseAST> operand;
  // BINARY
  BinaryOp bop = BinaryOp::ADD;
  std::unique_ptr<BaseAST> lhs;
  std::unique_ptr<BaseAST> rhs;
  // LVAL / CALL
  std::string ident;
  // LVAL: array indices (empty = no index)
  std::vector<std::unique_ptr<BaseAST>> indices;
  // CALL
  std::vector<std::unique_ptr<BaseAST>> args;

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;

  // Compile-time constant evaluation
  int EvalConst(SymbolTable &symtab) const;
  bool TryEvalConst(SymbolTable &symtab, int &result) const;
  bool HasSideEffect() const;

  // Generate LVal IR for array access. Returns result name.
  // If need_value is true, loads the final value; otherwise returns pointer.
  std::string DumpLValIR(std::ostream &os, int &counter,
                         SymbolTable &symtab, bool need_value = true) const;

 private:
  static const char *BopName(BinaryOp op);
  static const char *UopName(UnaryOp op);
};

// ============================================================
// InitVal AST (array initialization list)
// ============================================================

class InitValAST : public BaseAST {
 public:
  bool is_list = false;  // true: {...}, false: single Exp
  std::unique_ptr<BaseAST> exp;  // single expression (ExpAST*)
  std::vector<std::unique_ptr<BaseAST>> items;  // list items (InitValAST*)

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override {
    return "";  // not used directly
  }

  // Evaluate as constant (for global/const arrays)
  int EvalConst(SymbolTable &symtab) const {
    return dynamic_cast<ExpAST *>(exp.get())->EvalConst(symtab);
  }

  // Flatten init tree to constant values.
  // dims: array dimensions, dim_idx: current dimension
  // result: output flat array (pre-sized to total)
  // cursor: current write position in result
  void FlattenConst(const std::vector<int> &dims, size_t dim_idx,
                    std::vector<int> &result, size_t &cursor,
                    SymbolTable &symtab) const;

  // Generate store IR to initialize a local array.
  // base_ptr: the base alloc name
  // dims: array dimensions, dim_idx: current dimension
  // cursor: current flat index (passed by reference, updated in place)
  // counter: IR temp counter
  void GenLocalInit(std::ostream &os, int &counter, SymbolTable &symtab,
                    const std::string &base_ptr,
                    const std::vector<int> &dims, size_t dim_idx,
                    size_t &cursor) const;
};

// ============================================================
// If statement AST
// ============================================================

class IfStmtAST : public BaseAST {
 public:
  std::unique_ptr<BaseAST> cond;       // condition expression
  std::unique_ptr<BaseAST> then_stmt;  // then branch
  std::unique_ptr<BaseAST> else_stmt;  // else branch (null if no else)

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// ============================================================
// While statement AST
// ============================================================

class WhileStmtAST : public BaseAST {
 public:
  std::unique_ptr<BaseAST> cond;  // condition expression
  std::unique_ptr<BaseAST> body;  // loop body

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// ============================================================
// Statement AST
// ============================================================

class StmtAST : public BaseAST {
 public:
  enum Kind { RETURN, ASSIGN, EXP, EMPTY, BREAK, CONTINUE } kind;

  // RETURN: return Exp ;
  // EXP: Exp ; (expression is evaluated but result discarded)
  std::unique_ptr<BaseAST> exp;
  // ASSIGN: LVal = Exp ;
  std::string lval_ident;
  std::unique_ptr<BaseAST> rhs;
  // ASSIGN with array indices: lval_ident[indices] = rhs
  std::vector<std::unique_ptr<BaseAST>> lval_indices;

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// ============================================================
// Declaration AST
// ============================================================

// 常量定义
class ConstDefAST : public BaseAST {
 public:
  std::string ident;
  std::vector<int> dims;  // array dimensions (evaluated during DumpIR)
  std::vector<std::unique_ptr<BaseAST>> dim_exprs;  // raw ConstExp (from parser)
  std::unique_ptr<BaseAST> init;  // InitValAST

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// 变量定义
class VarDefAST : public BaseAST {
 public:
  std::string ident;
  std::vector<int> dims;  // array dimensions (evaluated during DumpIR)
  std::vector<std::unique_ptr<BaseAST>> dim_exprs;  // raw ConstExp (from parser)
  bool has_init = false;
  std::unique_ptr<BaseAST> init;  // InitValAST

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// 声明: ConstDecl | VarDecl
class DeclAST : public BaseAST {
 public:
  bool is_const = false;
  std::vector<std::unique_ptr<BaseAST>> defs;  // ConstDefAST or VarDefAST

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// ============================================================
// Block AST
// ============================================================

class BlockAST : public BaseAST {
 public:
  std::vector<std::unique_ptr<BaseAST>> items;  // Decl or Stmt

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// ============================================================
// FuncType AST
// ============================================================

class FuncTypeAST : public BaseAST {
 public:
  std::string type;

  void Dump() const override {
    std::cout << "FuncTypeAST { " << type << " }";
  }
  std::string DumpIR(std::ostream &, int &, SymbolTable &) const override {
    return "";
  }
};

// ============================================================
// Function params holder (parser helper)
// ============================================================

class FuncParamsAST : public BaseAST {
 public:
  std::vector<std::unique_ptr<BaseAST>> params;

  void Dump() const override {}
  std::string DumpIR(std::ostream &, int &, SymbolTable &) const override {
    return "";
  }
};

// ============================================================
// Function parameter AST
// ============================================================

class FuncParamAST : public BaseAST {
 public:
  std::string ident;
  bool is_array = false;       // int arr[] or int arr[][N]...
  std::vector<int> dims;       // remaining dimensions (evaluated during DumpIR)
  std::vector<std::unique_ptr<BaseAST>> dim_exprs;  // raw ConstExp (from parser)

  void Dump() const override {
    std::cout << ident;
    if (is_array) {
      std::cout << "[]";
      for (int d : dims) std::cout << "[" << d << "]";
    }
  }
  std::string DumpIR(std::ostream &, int &, SymbolTable &) const override {
    return "";
  }
};

// ============================================================
// FuncDef AST
// ============================================================

class FuncDefAST : public BaseAST {
 public:
  std::unique_ptr<BaseAST> func_type;
  std::string ident;
  std::vector<std::unique_ptr<BaseAST>> params;
  std::unique_ptr<BaseAST> block;

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// ============================================================
// CompUnit AST
// ============================================================

class CompUnitAST : public BaseAST {
 public:
  std::vector<std::unique_ptr<BaseAST>> items;

  void Dump() const override;
  std::string DumpIR(std::ostream &os, int &counter,
                     SymbolTable &symtab) const override;
};

// ============================================================
// ExpAST implementation
// ============================================================

inline const char *ExpAST::BopName(BinaryOp op) {
  switch (op) {
    case BinaryOp::ADD: return "add";
    case BinaryOp::SUB: return "sub";
    case BinaryOp::MUL: return "mul";
    case BinaryOp::DIV: return "div";
    case BinaryOp::MOD: return "mod";
    case BinaryOp::LT:  return "lt";
    case BinaryOp::GT:  return "gt";
    case BinaryOp::LE:  return "le";
    case BinaryOp::GE:  return "ge";
    case BinaryOp::EQ:  return "eq";
    case BinaryOp::NE:  return "ne";
    case BinaryOp::AND: return "and";
    case BinaryOp::OR:  return "or";
  }
  return "???";
}

inline const char *ExpAST::UopName(UnaryOp op) {
  switch (op) {
    case UnaryOp::POS: return "+";
    case UnaryOp::NEG: return "-";
    case UnaryOp::NOT: return "!";
  }
  return "?";
}

inline void ExpAST::Dump() const {
  switch (kind) {
    case NUMBER:
      std::cout << number;
      break;
    case LVAL:
      std::cout << ident;
      for (auto &idx : indices) {
        std::cout << "[";
        idx->Dump();
        std::cout << "]";
      }
      break;
    case CALL:
      std::cout << ident << "(";
      for (size_t i = 0; i < args.size(); ++i) {
        if (i) std::cout << ", ";
        args[i]->Dump();
      }
      std::cout << ")";
      break;
    case UNARY:
      std::cout << "(" << UopName(uop) << " ";
      operand->Dump();
      std::cout << ")";
      break;
    case BINARY:
      std::cout << "(" << BopName(bop) << " ";
      lhs->Dump();
      std::cout << " ";
      rhs->Dump();
      std::cout << ")";
      break;
  }
}

inline int ExpAST::EvalConst(SymbolTable &symtab) const {
  switch (kind) {
    case NUMBER:
      return number;
    case LVAL: {
      auto *entry = symtab.lookup(ident);
      assert(entry && entry->kind == SymbolEntry::CONST);
      return entry->const_val;
    }
    case UNARY: {
      int v = dynamic_cast<ExpAST *>(operand.get())->EvalConst(symtab);
      switch (uop) {
        case UnaryOp::POS: return +v;
        case UnaryOp::NEG: return -v;
        case UnaryOp::NOT: return !v;
      }
      return 0;
    }
    case BINARY: {
      int l = dynamic_cast<ExpAST *>(lhs.get())->EvalConst(symtab);
      int r = dynamic_cast<ExpAST *>(rhs.get())->EvalConst(symtab);
      switch (bop) {
        case BinaryOp::ADD: return l + r;
        case BinaryOp::SUB: return l - r;
        case BinaryOp::MUL: return l * r;
        case BinaryOp::DIV: return l / r;
        case BinaryOp::MOD: return l % r;
        case BinaryOp::LT:  return l < r;
        case BinaryOp::GT:  return l > r;
        case BinaryOp::LE:  return l <= r;
        case BinaryOp::GE:  return l >= r;
        case BinaryOp::EQ:  return l == r;
        case BinaryOp::NE:  return l != r;
        case BinaryOp::AND: return l && r;
        case BinaryOp::OR:  return l || r;
      }
      return 0;
    }
    case CALL:
      assert(false);  // cannot eval const
      return 0;
  }
}

inline bool ExpAST::TryEvalConst(SymbolTable &symtab, int &result) const {
  switch (kind) {
    case NUMBER:
      result = number;
      return true;
    case LVAL: {
      if (!indices.empty()) return false;
      auto *entry = symtab.lookup(ident);
      if (!entry || entry->kind != SymbolEntry::CONST) return false;
      result = entry->const_val;
      return true;
    }
    case UNARY: {
      int v = 0;
      if (!dynamic_cast<ExpAST *>(operand.get())->TryEvalConst(symtab, v)) {
        return false;
      }
      switch (uop) {
        case UnaryOp::POS: result = +v; return true;
        case UnaryOp::NEG: result = -v; return true;
        case UnaryOp::NOT: result = !v; return true;
      }
      return false;
    }
    case BINARY: {
      int l = 0, r = 0;
      if (!dynamic_cast<ExpAST *>(lhs.get())->TryEvalConst(symtab, l) ||
          !dynamic_cast<ExpAST *>(rhs.get())->TryEvalConst(symtab, r)) {
        return false;
      }
      switch (bop) {
        case BinaryOp::ADD: result = l + r; return true;
        case BinaryOp::SUB: result = l - r; return true;
        case BinaryOp::MUL: result = l * r; return true;
        case BinaryOp::DIV:
          if (r == 0) return false;
          result = l / r;
          return true;
        case BinaryOp::MOD:
          if (r == 0) return false;
          result = l % r;
          return true;
        case BinaryOp::LT:  result = l < r; return true;
        case BinaryOp::GT:  result = l > r; return true;
        case BinaryOp::LE:  result = l <= r; return true;
        case BinaryOp::GE:  result = l >= r; return true;
        case BinaryOp::EQ:  result = l == r; return true;
        case BinaryOp::NE:  result = l != r; return true;
        case BinaryOp::AND: result = l && r; return true;
        case BinaryOp::OR:  result = l || r; return true;
      }
      return false;
    }
    case CALL:
      return false;
  }
  return false;
}

inline bool ExpAST::HasSideEffect() const {
  switch (kind) {
    case NUMBER:
      return false;
    case LVAL:
      for (auto &idx : indices) {
        if (dynamic_cast<ExpAST *>(idx.get())->HasSideEffect()) return true;
      }
      return false;
    case UNARY:
      return dynamic_cast<ExpAST *>(operand.get())->HasSideEffect();
    case BINARY:
      return dynamic_cast<ExpAST *>(lhs.get())->HasSideEffect() ||
             dynamic_cast<ExpAST *>(rhs.get())->HasSideEffect();
    case CALL:
      return true;
  }
  return true;
}

// ============================================================
// InitValAST implementation
// ============================================================

inline void InitValAST::Dump() const {
  if (is_list) {
    std::cout << "{";
    for (size_t i = 0; i < items.size(); ++i) {
      if (i) std::cout << ", ";
      items[i]->Dump();
    }
    std::cout << "}";
  } else {
    exp->Dump();
  }
}

// Compute product of dims[dim_idx..]
inline int product_dims(const std::vector<int> &dims, size_t dim_idx) {
  int p = 1;
  for (size_t i = dim_idx; i < dims.size(); ++i) p *= dims[i];
  return p;
}

inline void InitValAST::FlattenConst(const std::vector<int> &dims,
                                     size_t dim_idx,
                                     std::vector<int> &result, size_t &cursor,
                                     SymbolTable &symtab) const {
  int n = dims[dim_idx];
  int sub = product_dims(dims, dim_idx + 1);
  size_t start = cursor;

  if (!is_list) {
    result[cursor++] = dynamic_cast<ExpAST *>(exp.get())->EvalConst(symtab);
    // Zero-fill to next sub-array boundary within this level.
    // For innermost dim, sub=1, so no zero-fill.
    while (cursor % sub != 0 && cursor < start + (size_t)n * sub) {
      result[cursor++] = 0;
    }
    // Fill remaining to n*sub
    while (cursor < start + (size_t)n * sub) result[cursor++] = 0;
    return;
  }

  // Process list items
  for (auto &item : items) {
    auto *item_init = dynamic_cast<InitValAST *>(item.get());

    if (item_init->is_list) {
      // Determine alignment: find largest span that aligns with cursor
      size_t item_dim = dims.size();  // default: innermost
      int prod = 1;
      for (int k = static_cast<int>(dims.size()) - 1;
           k >= static_cast<int>(dim_idx) + 1; --k) {
        prod *= dims[k];
        if ((cursor - start) % prod == 0) {
          item_dim = k;
        } else {
          break;
        }
      }
      if (item_dim == dims.size()) {
        // Empty list with no alignment found: fill one innermost slot with 0
        // then zero-fill to next innermost boundary
        result[cursor++] = 0;
        while (cursor % dims.back() != 0 && cursor < start + (size_t)n * sub) {
          result[cursor++] = 0;
        }
      } else {
        size_t before = cursor;
        item_init->FlattenConst(dims, item_dim, result, cursor, symtab);
        int span = product_dims(dims, item_dim);
        cursor = before + span;
      }
    } else {
      // Scalar: fill one innermost position
      result[cursor++] = dynamic_cast<ExpAST *>(item_init->exp.get())
                             ->EvalConst(symtab);
    }
  }

  // Zero-fill remaining
  while (cursor < start + (size_t)n * sub) result[cursor++] = 0;
}

// Generate getelemptr chain for a flat index into multi-dimensional array
inline std::string emit_getelemptr_chain(std::ostream &os, int &counter,
                                          const std::string &base_ptr,
                                          const std::vector<int> &dims,
                                          size_t flat_idx) {
  std::string ptr = base_ptr;
  size_t remaining = flat_idx;
  for (size_t d = 0; d < dims.size(); ++d) {
    int sub = 1;
    for (size_t s = d + 1; s < dims.size(); ++s) sub *= dims[s];
    int idx = static_cast<int>(remaining / sub);
    remaining %= sub;
    std::string tmp = "%" + std::to_string(counter++);
    os << "  " << tmp << " = getelemptr " << ptr << ", " << idx << "\n";
    ptr = tmp;
  }
  return ptr;
}

inline void InitValAST::GenLocalInit(std::ostream &os, int &counter,
                                     SymbolTable &symtab,
                                     const std::string &base_ptr,
                                     const std::vector<int> &dims,
                                     size_t dim_idx,
                                     size_t &cursor) const {
  int n = dims[dim_idx];
  int sub = product_dims(dims, dim_idx + 1);
  size_t start = cursor;

  // Always use full dims for emit_getelemptr_chain (cursor is absolute flat index)
  const std::vector<int> &full_dims = dims;

  if (!is_list) {
    // Single expression: generate getelemptr chain + store
    std::string ptr_name = emit_getelemptr_chain(os, counter, base_ptr,
                                                  full_dims, cursor);
    auto val = dynamic_cast<ExpAST *>(exp.get())->DumpIR(os, counter, symtab);
    os << "  store " << val << ", " << ptr_name << "\n";
    cursor++;
    // Zero-fill remaining to n*sub
    while (cursor < start + (size_t)n * sub) {
      std::string zp = emit_getelemptr_chain(os, counter, base_ptr,
                                              full_dims, cursor);
      os << "  store 0, " << zp << "\n";
      cursor++;
    }
    return;
  }

  // Process list items
  for (auto &item : items) {
    auto *item_init = dynamic_cast<InitValAST *>(item.get());

    if (item_init->is_list) {
      size_t item_dim = dims.size();
      int prod = 1;
      for (int k = static_cast<int>(dims.size()) - 1;
           k >= static_cast<int>(dim_idx) + 1; --k) {
        prod *= dims[k];
        if ((cursor - start) % prod == 0) {
          item_dim = k;
        } else {
          break;
        }
      }
      if (item_dim == dims.size()) {
        // No alignment: empty list, zero-fill one innermost slot
        std::string zp = emit_getelemptr_chain(os, counter, base_ptr,
                                                full_dims, cursor);
        os << "  store 0, " << zp << "\n";
        cursor++;
      } else {
        size_t before = cursor;
        item_init->GenLocalInit(os, counter, symtab, base_ptr,
                                dims, item_dim, cursor);
        int span = product_dims(dims, item_dim);
        cursor = before + span;
      }
    } else {
      // Scalar: generate getelemptr chain + store
      std::string ptr_name = emit_getelemptr_chain(os, counter, base_ptr,
                                                    full_dims, cursor);
      auto val = dynamic_cast<ExpAST *>(item_init->exp.get())
                     ->DumpIR(os, counter, symtab);
      os << "  store " << val << ", " << ptr_name << "\n";
      cursor++;
    }
  }

  // Zero-fill remaining
  while (cursor < start + (size_t)n * sub) {
    std::string zp = emit_getelemptr_chain(os, counter, base_ptr,
                                            full_dims, cursor);
    os << "  store 0, " << zp << "\n";
    cursor++;
  }
}

// Write nested aggregate from flat values array
inline void write_aggregate(std::ostream &os, const std::vector<int> &values,
                            const std::vector<int> &dims, size_t dim_idx,
                            size_t &pos) {
  if (dim_idx == dims.size()) {
    os << values[pos++];
    return;
  }
  int n = dims[dim_idx];
  os << "{";
  for (int i = 0; i < n; ++i) {
    if (i) os << ", ";
    write_aggregate(os, values, dims, dim_idx + 1, pos);
  }
  os << "}";
}

// ============================================================
// ExpAST DumpLValIR: generate array indexing IR
// ============================================================

inline std::string ExpAST::DumpLValIR(std::ostream &os, int &counter,
                                       SymbolTable &symtab,
                                       bool need_value) const {
  auto *entry = symtab.lookup(ident);
  assert(entry);
  int effective_dims = static_cast<int>(entry->dims.size()) + (entry->is_ptr ? 1 : 0);
  int n_indices = static_cast<int>(indices.size());

  if (entry->kind == SymbolEntry::CONST) {
    return std::to_string(entry->const_val);
  }

  // Build pointer chain
  std::string ptr;
  if (entry->is_ptr) {
    // Load the stored pointer first
    std::string tmp = "%" + std::to_string(counter++);
    os << "  " << tmp << " = load " << entry->ir_name << "\n";
    ptr = tmp;
  } else {
    ptr = entry->ir_name;
  }

  // Generate getelemptr/getptr for each index
  for (int i = 0; i < n_indices; ++i) {
    auto idx_val = dynamic_cast<ExpAST *>(indices[i].get())
                       ->DumpIR(os, counter, symtab);
    std::string tmp = "%" + std::to_string(counter++);
    if (entry->is_ptr && i == 0) {
      // First index on an array param: use getptr
      os << "  " << tmp << " = getptr " << ptr << ", " << idx_val << "\n";
    } else {
      os << "  " << tmp << " = getelemptr " << ptr << ", " << idx_val << "\n";
    }
    ptr = tmp;
  }

  // If we need the value at the element level: load
  if (need_value && n_indices == effective_dims) {
    std::string tmp = "%" + std::to_string(counter++);
    os << "  " << tmp << " = load " << ptr << "\n";
    return tmp;
  }

  // Partial deref: decay pointer-to-array to pointer-to-first-element
  if (n_indices < effective_dims) {
    std::string tmp = "%" + std::to_string(counter++);
    os << "  " << tmp << " = getelemptr " << ptr << ", 0\n";
    ptr = tmp;
  }

  return ptr;
}

inline std::string ExpAST::DumpIR(std::ostream &os, int &counter,
                                   SymbolTable &symtab) const {
  auto is_pure_num = [](const std::string& s) -> bool {
    if (s.empty()) return false;
    size_t i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
    if (i >= s.size()) return false;
    for (; i < s.size(); ++i) if (!std::isdigit(s[i])) return false;
    return true;
  };

  int const_result = 0;
  if (TryEvalConst(symtab, const_result)) {
    return std::to_string(const_result);
  }

  switch (kind) {
    case NUMBER:
      return std::to_string(number);

    case LVAL: {
      // If it's an array type without indices, decay to pointer to first element
      auto *entry = symtab.lookup(ident);
      assert(entry);

      if (entry->kind == SymbolEntry::CONST) {
        return std::to_string(entry->const_val);
      }

      bool is_array_type = !entry->dims.empty() || entry->is_ptr;

      if (is_array_type && indices.empty()) {
        // Array decay: return pointer to first element
        std::string ptr;
        if (entry->is_ptr) {
          std::string tmp = "%" + std::to_string(counter++);
          os << "  " << tmp << " = load " << entry->ir_name << "\n";
          ptr = tmp;
        } else {
          std::string tmp = "%" + std::to_string(counter++);
          os << "  " << tmp << " = getelemptr " << entry->ir_name << ", 0\n";
          ptr = tmp;
        }
        return ptr;
      }

      // Scalar variable or array with indices
      int effective_dims = static_cast<int>(entry->dims.size()) + (entry->is_ptr ? 1 : 0);
      bool need_load = indices.size() == (size_t)effective_dims;
      return DumpLValIR(os, counter, symtab, need_load);
    }

    case UNARY: {
      auto val = dynamic_cast<ExpAST *>(operand.get())
                     ->DumpIR(os, counter, symtab);
      if (uop == UnaryOp::POS) return val;
      // Self-selected mid-end: constant folding for unary
      if (is_pure_num(val)) {
        long long v = std::stoll(val);
        if (uop == UnaryOp::NEG) return std::to_string(-v);
        if (uop == UnaryOp::NOT) return std::to_string(v == 0 ? 1 : 0);
      }
      std::string tmp = "%" + std::to_string(counter++);
      if (uop == UnaryOp::NEG)
        os << "  " << tmp << " = sub 0, " << val << "\n";
      else
        os << "  " << tmp << " = eq " << val << ", 0\n";
      return tmp;
    }

    case BINARY: {{

      if (bop == BinaryOp::OR || bop == BinaryOp::AND) {
        std::string sc_var = symtab.alloc_name("sc");
        symtab.add_pending_alloc("  " + sc_var + " = alloc i32\n");

        auto lhs_val_sc = dynamic_cast<ExpAST *>(lhs.get())
                              ->DumpIR(os, counter, symtab);

        int sc_id = counter++;
        std::string sc_check = "%sc_check_" + std::to_string(sc_id);
        std::string sc_br = "%sc_br_" + std::to_string(sc_id);
        std::string sc_end = "%sc_end_" + std::to_string(sc_id);

        if (bop == BinaryOp::OR) {
          os << "  br " << lhs_val_sc << ", " << sc_br << ", " << sc_check << "\n";
        } else {
          os << "  br " << lhs_val_sc << ", " << sc_check << ", " << sc_br << "\n";
        }

        os << sc_check << ":\n";
        auto rhs_val_sc = dynamic_cast<ExpAST *>(rhs.get())
                              ->DumpIR(os, counter, symtab);
        std::string rhs_ne = "%" + std::to_string(counter++);
        os << "  " << rhs_ne << " = ne " << rhs_val_sc << ", 0\n";
        os << "  store " << rhs_ne << ", " << sc_var << "\n";
        os << "  jump " << sc_end << "\n";

        os << sc_br << ":\n";
        os << "  store " << (bop == BinaryOp::OR ? "1" : "0")
           << ", " << sc_var << "\n";
        os << "  jump " << sc_end << "\n";

        os << sc_end << ":\n";
        std::string tmp_sc = "%" + std::to_string(counter++);
        os << "  " << tmp_sc << " = load " << sc_var << "\n";
        return tmp_sc;
      }

      auto lhs_val = dynamic_cast<ExpAST *>(lhs.get())
                         ->DumpIR(os, counter, symtab);
      auto rhs_val = dynamic_cast<ExpAST *>(rhs.get())
                         ->DumpIR(os, counter, symtab);

      // Self-selected mid-end optimization (侧重中端, 对应 lec1 实践第二条示例):
      // Constant folding during IR generation. If both operands are numeric
      // constants (after recursive folding), compute at compile time and
      // return the literal without emitting the arithmetic instruction.
      // This reduces the size of generated Koopa IR for const-heavy code.
      if (is_pure_num(lhs_val) && is_pure_num(rhs_val)) {
        long long l = std::stoll(lhs_val);
        long long r = std::stoll(rhs_val);
        long long res = 0;
        bool ok = true;
        switch (bop) {
          case BinaryOp::ADD: res = l + r; break;
          case BinaryOp::SUB: res = l - r; break;
          case BinaryOp::MUL: res = l * r; break;
          case BinaryOp::DIV: if (r == 0) ok = false; else res = l / r; break;
          case BinaryOp::MOD: if (r == 0) ok = false; else res = l % r; break;
          case BinaryOp::LT:  res = l < r; break;
          case BinaryOp::GT:  res = l > r; break;
          case BinaryOp::LE:  res = l <= r; break;
          case BinaryOp::GE:  res = l >= r; break;
          case BinaryOp::EQ:  res = l == r; break;
          case BinaryOp::NE:  res = l != r; break;
          default: ok = false; break;
        }
        if (ok) {
          return std::to_string(res);
        }
      }

      std::string tmp = "%" + std::to_string(counter++);
      os << "  " << tmp << " = " << BopName(bop)
         << " " << lhs_val << ", " << rhs_val << "\n";
      return tmp;
    }}  // end BINARY

    case CALL: {
      // Evaluate arguments
      std::string args_ir;
      for (size_t i = 0; i < args.size(); ++i) {
        if (i) args_ir += ", ";
        args_ir += dynamic_cast<ExpAST *>(args[i].get())->DumpIR(os, counter, symtab);
      }

      auto *entry = symtab.lookup(ident);
      if (entry && entry->kind == SymbolEntry::FUNC && entry->is_void) {
        os << "  call @" << ident << "(" << args_ir << ")\n";
        return "";
      }

      std::string tmp = "%" + std::to_string(counter++);
      os << "  " << tmp << " = call @" << ident << "(" << args_ir << ")\n";
      return tmp;
    }
  }
  return "";
}

// ============================================================
// IfStmtAST
// ============================================================

inline void IfStmtAST::Dump() const {
  std::cout << "IfStmtAST { if (";
  cond->Dump();
  std::cout << ") ";
  then_stmt->Dump();
  if (else_stmt) {
    std::cout << " else ";
    else_stmt->Dump();
  }
  std::cout << " }";
}

inline std::string IfStmtAST::DumpIR(std::ostream &os, int &counter,
                                      SymbolTable &symtab) const {
  auto cond_exp = dynamic_cast<ExpAST *>(cond.get());
  std::string cond_val = cond_exp->DumpIR(os, counter, symtab);

  auto is_pure_num = [](const std::string& s) -> bool {
    if (s.empty()) return false;
    size_t i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
    if (i >= s.size()) return false;
    for (; i < s.size(); ++i) if (!std::isdigit(s[i])) return false;
    return true;
  };

  // Self-selected mid-end opt: constant branch simplification + DCE of dead path.
  // If the condition folded to a numeric literal during DumpIR (thanks to
  // expression-level constant folding above), we statically decide the branch,
  // emit a jump (or nothing) to the taken side ONLY, and NEVER call DumpIR
  // on the dead side. This eliminates the dead branch's IR entirely.
  if (is_pure_num(cond_val)) {
    long long c = std::stoll(cond_val);
    std::string then_bb = "%then_" + std::to_string(counter++);
    std::string else_bb = else_stmt ? ("%else_" + std::to_string(counter++)) : "";
    std::string end_bb = "%end_" + std::to_string(counter++);

    if (c != 0) {
      // const true: only then side
      os << "  jump " << then_bb << "\n";
      os << then_bb << ":\n";
      auto then_ret = then_stmt->DumpIR(os, counter, symtab);
      bool then_has_ret = !then_ret.empty();
      if (!then_has_ret) {
        os << "  jump " << end_bb << "\n";
        os << end_bb << ":\n";
      }
      return then_has_ret ? (then_ret == "ret" ? "ret" : "jmp") : "";
    } else {
      // const false: only else side (if any)
      if (else_stmt) {
        os << "  jump " << else_bb << "\n";
        os << else_bb << ":\n";
        auto else_ret = else_stmt->DumpIR(os, counter, symtab);
        bool else_has_ret = !else_ret.empty();
        if (!else_has_ret) {
          os << "  jump " << end_bb << "\n";
          os << end_bb << ":\n";
        }
        return else_has_ret ? (else_ret == "ret" ? "ret" : "jmp") : "";
      } else {
        // if (false) { }  -- complete no-op, fallthrough to code after the if
        // No labels or jumps emitted for this if. Perfect DCE.
        return "";
      }
    }
  }

  // Normal (non-const) case
  std::string then_bb = "%then_" + std::to_string(counter++);
  std::string else_bb = else_stmt ? ("%else_" + std::to_string(counter++)) : "";
  std::string end_bb = "%end_" + std::to_string(counter++);

  os << "  br " << cond_val << ", " << then_bb << ", "
     << (else_stmt ? else_bb : end_bb) << "\n";

  os << then_bb << ":\n";
  auto then_ret = then_stmt->DumpIR(os, counter, symtab);
  bool then_has_ret = !then_ret.empty();
  if (!then_has_ret) {
    os << "  jump " << end_bb << "\n";
  }

  bool else_has_ret = false;
  std::string else_ret_val;
  if (else_stmt) {
    os << else_bb << ":\n";
    else_ret_val = else_stmt->DumpIR(os, counter, symtab);
    else_has_ret = !else_ret_val.empty();
    if (!else_has_ret) {
      os << "  jump " << end_bb << "\n";
    }
  }

  if (else_stmt && then_has_ret && else_has_ret) {
    if (then_ret != "ret" || else_ret_val != "ret") return "jmp";
    return "ret";
  }

  os << end_bb << ":\n";
  return "";
}

// ============================================================
// WhileStmtAST
// ============================================================

inline void WhileStmtAST::Dump() const {
  std::cout << "WhileStmtAST { while (";
  cond->Dump();
  std::cout << ") ";
  body->Dump();
  std::cout << " }";
}

inline std::string WhileStmtAST::DumpIR(std::ostream &os, int &counter,
                                         SymbolTable &symtab) const {
  auto cond_exp = dynamic_cast<ExpAST *>(cond.get());

  // If the loop condition is a compile-time constant false expression, the
  // body is unreachable and can be eliminated before emitting any CFG.
  int const_cond = 0;
  if (cond_exp->TryEvalConst(symtab, const_cond) && const_cond == 0) {
    return "";
  }

  // Normal while generation. Cond computation happens inside the loop header (correct for loops).
  std::string entry_bb = "%while_entry_" + std::to_string(counter++);
  std::string body_bb = "%while_body_" + std::to_string(counter++);
  std::string end_bb = "%end_" + std::to_string(counter++);

  os << "  jump " << entry_bb << "\n";

  os << entry_bb << ":\n";
  auto cond_val = cond_exp->DumpIR(os, counter, symtab);
  os << "  br " << cond_val << ", " << body_bb << ", " << end_bb << "\n";

  os << body_bb << ":\n";
  symtab.push_loop(entry_bb, end_bb);
  auto body_ret = body->DumpIR(os, counter, symtab);
  symtab.pop_loop();
  if (!body_ret.empty() && body_ret != "ret") {
    std::string cont_bb = "%while_body_" + std::to_string(counter++);
    os << cont_bb << ":\n";
    os << "  jump " << entry_bb << "\n";
  } else if (body_ret.empty()) {
    os << "  jump " << entry_bb << "\n";
  }

  os << end_bb << ":\n";
  return "";
}

// ============================================================
// StmtAST
// ============================================================

inline void StmtAST::Dump() const {
  switch (kind) {
    case RETURN:
      std::cout << "StmtAST { return";
      if (exp) {
        std::cout << " ";
        exp->Dump();
      }
      std::cout << "; }";
      break;
    case ASSIGN:
      std::cout << "StmtAST { " << lval_ident;
      for (auto &idx : lval_indices) {
        std::cout << "[";
        idx->Dump();
        std::cout << "]";
      }
      std::cout << " = ";
      rhs->Dump();
      std::cout << "; }";
      break;
    case EXP:
      std::cout << "StmtAST { ";
      if (exp) exp->Dump();
      std::cout << "; }";
      break;
    case EMPTY:
      std::cout << "StmtAST { ; }";
      break;
    case BREAK:
      std::cout << "StmtAST { break; }";
      break;
    case CONTINUE:
      std::cout << "StmtAST { continue; }";
      break;
  }
}

inline std::string StmtAST::DumpIR(std::ostream &os, int &counter,
                                    SymbolTable &symtab) const {
  if (kind == RETURN) {
    if (exp) {
      auto val = dynamic_cast<ExpAST *>(exp.get())->DumpIR(os, counter, symtab);
      os << "  ret " << val << "\n";
    } else {
      os << "  ret\n";
    }
    return "ret";
  }
  if (kind == ASSIGN) {
    auto *entry = symtab.lookup(lval_ident);
    assert(entry);

    if (lval_indices.empty() && entry->dims.empty() && !entry->is_ptr) {
      // Scalar assignment
      auto val = dynamic_cast<ExpAST *>(rhs.get())->DumpIR(os, counter, symtab);
      os << "  store " << val << ", " << entry->ir_name << "\n";
      return "";
    }

    // Array element assignment: compute pointer, then store
    std::string ptr;
    if (entry->is_ptr) {
      std::string tmp = "%" + std::to_string(counter++);
      os << "  " << tmp << " = load " << entry->ir_name << "\n";
      ptr = tmp;
    } else {
      ptr = entry->ir_name;
    }

    for (size_t i = 0; i < lval_indices.size(); ++i) {
      auto idx_val = dynamic_cast<ExpAST *>(lval_indices[i].get())
                         ->DumpIR(os, counter, symtab);
      std::string tmp = "%" + std::to_string(counter++);
      if (entry->is_ptr && i == 0) {
        os << "  " << tmp << " = getptr " << ptr << ", " << idx_val << "\n";
      } else {
        os << "  " << tmp << " = getelemptr " << ptr << ", " << idx_val << "\n";
      }
      ptr = tmp;
    }

    auto val = dynamic_cast<ExpAST *>(rhs.get())->DumpIR(os, counter, symtab);
    os << "  store " << val << ", " << ptr << "\n";
    return "";
  }
  if (kind == EXP) {
    if (exp) {
      auto *expr = dynamic_cast<ExpAST *>(exp.get());
      // Simple DCE: a discarded expression with no calls cannot affect SysY
      // program state, so do not emit its load/arithmetic/control-flow IR.
      if (expr->HasSideEffect()) {
        expr->DumpIR(os, counter, symtab);
      }
    }
    return "";
  }
  if (kind == BREAK) {
    auto loop = symtab.current_loop();
    os << "  jump " << loop.end_bb << "\n";
    return "jmp";
  }
  if (kind == CONTINUE) {
    auto loop = symtab.current_loop();
    os << "  jump " << loop.entry_bb << "\n";
    return "jmp";
  }
  // EMPTY
  return "";
}

// ============================================================
// ConstDefAST
// ============================================================

inline void ConstDefAST::Dump() const {
  std::cout << ident;
  for (auto &de : dim_exprs) {
    std::cout << "[";
    de->Dump();
    std::cout << "]";
  }
  std::cout << " = ";
  init->Dump();
}

inline std::string ConstDefAST::DumpIR(std::ostream &os, int &counter,
                                        SymbolTable &symtab) const {
  // Evaluate dimension expressions
  if (dims.empty() && !dim_exprs.empty()) {
    for (auto &de : dim_exprs) {
      const_cast<ConstDefAST *>(this)->dims.push_back(
          dynamic_cast<ExpAST *>(de.get())->EvalConst(symtab));
    }
  }
  if (dims.empty()) {
    // Scalar constant
    int val = dynamic_cast<InitValAST *>(init.get())->EvalConst(symtab);
    symtab.insert(ident, {SymbolEntry::CONST, val, ""});
    return "";
  }

  // Array constant: compute all values and generate global/aggregate
  int total = 1;
  for (int d : dims) total *= d;
  std::vector<int> values(total, 0);

  // Build IR type string
  std::string type_str = "i32";
  for (auto it = dims.rbegin(); it != dims.rend(); ++it) {
    type_str = "[" + type_str + ", " + std::to_string(*it) + "]";
  }

  if (symtab.is_global()) {
    // Generate global aggregate constant
    size_t cursor = 0;
    dynamic_cast<InitValAST *>(init.get())
        ->FlattenConst(dims, 0, values, cursor, symtab);

    // Check if all zeros → use zeroinit
    bool all_zero = true;
    for (int v : values) { if (v != 0) { all_zero = false; break; } }

    if (all_zero) {
      os << "global @" << ident << " = alloc " << type_str << ", zeroinit\n";
    } else {
      os << "global @" << ident << " = alloc " << type_str << ", ";
      size_t pos = 0;
      write_aggregate(os, values, dims, 0, pos);
      os << "\n";
    }
    symtab.insert(ident, {SymbolEntry::VAR, 0, "@" + ident, false, dims, false});
  } else {
    // Local constant array: store values just like a regular array
    // Alloc and then store
    std::string alloc_name = symtab.alloc_name(ident);
    symtab.add_pending_alloc("  " + alloc_name + " = alloc " + type_str + "\n");
    symtab.insert(ident, {SymbolEntry::VAR, 0, alloc_name, false, dims, false});

    size_t cursor = 0;
    dynamic_cast<InitValAST *>(init.get())
        ->FlattenConst(dims, 0, values, cursor, symtab);

    for (size_t i = 0; i < values.size(); ++i) {
      std::string ptr = emit_getelemptr_chain(os, counter, alloc_name,
                                               dims, i);
      os << "  store " << values[i] << ", " << ptr << "\n";
    }
  }
  return "";
}

// ============================================================
// VarDefAST
// ============================================================

inline void VarDefAST::Dump() const {
  std::cout << ident;
  for (auto &de : dim_exprs) {
    std::cout << "[";
    de->Dump();
    std::cout << "]";
  }
  if (has_init) {
    std::cout << " = ";
    init->Dump();
  }
}

inline std::string VarDefAST::DumpIR(std::ostream &os, int &counter,
                                      SymbolTable &symtab) const {
  // Evaluate dimension expressions
  if (dims.empty() && !dim_exprs.empty()) {
    for (auto &de : dim_exprs) {
      const_cast<VarDefAST *>(this)->dims.push_back(
          dynamic_cast<ExpAST *>(de.get())->EvalConst(symtab));
    }
  }
  if (dims.empty()) {
    // Scalar variable (existing logic)
    if (symtab.is_global()) {
      if (has_init) {
        int val = dynamic_cast<InitValAST *>(init.get())->EvalConst(symtab);
        os << "global @" << ident << " = alloc i32, " << val << "\n";
      } else {
        os << "global @" << ident << " = alloc i32, zeroinit\n";
      }
      symtab.insert(ident, {SymbolEntry::VAR, 0, "@" + ident});
      return "";
    }

    std::string alloc_name = symtab.alloc_name(ident);
    symtab.add_pending_alloc("  " + alloc_name + " = alloc i32\n");
    symtab.insert(ident, {SymbolEntry::VAR, 0, alloc_name});

    if (has_init) {
      auto *init_ast = dynamic_cast<InitValAST *>(init.get());
      std::string val;
      if (!init_ast->is_list) {
        val = dynamic_cast<ExpAST *>(init_ast->exp.get())
                  ->DumpIR(os, counter, symtab);
      } else {
        val = std::to_string(init_ast->EvalConst(symtab));
      }
      os << "  store " << val << ", " << alloc_name << "\n";
    }
    return "";
  }

  // Array variable
  int total = 1;
  for (int d : dims) total *= d;

  // Build IR type string
  std::string type_str = "i32";
  for (auto it = dims.rbegin(); it != dims.rend(); ++it) {
    type_str = "[" + type_str + ", " + std::to_string(*it) + "]";
  }

  if (symtab.is_global()) {
    if (!has_init) {
      os << "global @" << ident << " = alloc " << type_str << ", zeroinit\n";
    } else {
      std::vector<int> values(total, 0);
      size_t cursor = 0;
      dynamic_cast<InitValAST *>(init.get())
          ->FlattenConst(dims, 0, values, cursor, symtab);

      bool all_zero = true;
      for (int v : values) { if (v != 0) { all_zero = false; break; } }

      if (all_zero) {
        os << "global @" << ident << " = alloc " << type_str << ", zeroinit\n";
      } else {
        os << "global @" << ident << " = alloc " << type_str << ", ";
        size_t pos = 0;
        write_aggregate(os, values, dims, 0, pos);
        os << "\n";
      }
    }
    symtab.insert(ident, {SymbolEntry::VAR, 0, "@" + ident, false, dims, false});
    return "";
  }

  // Local array: alloc first (pending), then init
  std::string alloc_name = symtab.alloc_name(ident);
  symtab.add_pending_alloc("  " + alloc_name + " = alloc " + type_str + "\n");
  symtab.insert(ident, {SymbolEntry::VAR, 0, alloc_name, false, dims, false});

  if (has_init) {
    size_t cursor = 0;
    dynamic_cast<InitValAST *>(init.get())
        ->GenLocalInit(os, counter, symtab, alloc_name, dims, 0, cursor);
  }
  return "";
}

// ============================================================
// DeclAST
// ============================================================

inline void DeclAST::Dump() const {
  std::cout << (is_const ? "const " : "") << "int ";
  for (size_t i = 0; i < defs.size(); ++i) {
    if (i > 0) std::cout << ", ";
    defs[i]->Dump();
  }
}

inline std::string DeclAST::DumpIR(std::ostream &os, int &counter,
                                    SymbolTable &symtab) const {
  for (auto &def : defs) {
    if (is_const) {
      dynamic_cast<ConstDefAST *>(def.get())->DumpIR(os, counter, symtab);
    } else {
      dynamic_cast<VarDefAST *>(def.get())->DumpIR(os, counter, symtab);
    }
  }
  return "";
}

// ============================================================
// BlockAST
// ============================================================

inline void BlockAST::Dump() const {
  std::cout << "BlockAST {";
  for (auto &item : items) {
    std::cout << " ";
    item->Dump();
  }
  std::cout << " }";
}

inline std::string BlockAST::DumpIR(std::ostream &os, int &counter,
                                     SymbolTable &symtab) const {
  symtab.enter_scope();
  for (auto &item : items) {
    auto result = item->DumpIR(os, counter, symtab);
    if (!result.empty()) {
      symtab.exit_scope();
      return result;
    }
  }
  symtab.exit_scope();
  return "";
}

// ============================================================
// FuncDefAST
// ============================================================

inline void FuncDefAST::Dump() const {
  std::cout << "FuncDefAST { ";
  func_type->Dump();
  std::cout << ", " << ident;
  if (!params.empty()) {
    std::cout << "(";
    for (size_t i = 0; i < params.size(); ++i) {
      if (i) std::cout << ", ";
      params[i]->Dump();
    }
    std::cout << ")";
  }
  std::cout << ", ";
  block->Dump();
  std::cout << " }";
}

inline std::string FuncDefAST::DumpIR(std::ostream &os, int &counter,
                                       SymbolTable &symtab) const {
  auto *ftype = dynamic_cast<FuncTypeAST *>(func_type.get());
  bool is_void = ftype->type == "void";
  symtab.insert(ident, {SymbolEntry::FUNC, 0, "", is_void});

  // Pre-evaluate array param dimensions before signature
  for (size_t i = 0; i < params.size(); ++i) {
    auto *p = dynamic_cast<FuncParamAST *>(params[i].get());
    if (p->is_array && p->dims.empty() && !p->dim_exprs.empty()) {
      for (auto &de : p->dim_exprs) {
        p->dims.push_back(
            dynamic_cast<ExpAST *>(de.get())->EvalConst(symtab));
      }
    }
  }

  // Function signature
  os << "fun @" << ident << "(";
  std::vector<std::string> param_ir_names;
  for (size_t i = 0; i < params.size(); ++i) {
    auto *p = dynamic_cast<FuncParamAST *>(params[i].get());
    if (i) os << ", ";
    std::string ir_name = "%arg_" + std::to_string(counter++);
    param_ir_names.push_back(ir_name);

    if (p->is_array) {
      // Array param: type is *[...dims]
      // e.g., int arr[] → *i32
      //       int arr[][10] → *[i32, 10]
      std::string ty = "i32";
      for (auto it = p->dims.rbegin(); it != p->dims.rend(); ++it) {
        ty = "[" + ty + ", " + std::to_string(*it) + "]";
      }
      ty = "*" + ty;
      os << ir_name << ": " << ty;
    } else {
      os << ir_name << ": i32";
    }
  }
  os << ")";
  if (!is_void) os << ": i32";
  os << " {\n%entry:\n";

  // Enter function scope
  symtab.enter_scope();

  // Store params to local allocs
  for (size_t i = 0; i < params.size(); ++i) {
    auto *p = dynamic_cast<FuncParamAST *>(params[i].get());

    // Evaluate array param dimension expressions
    if (p->is_array && p->dims.empty() && !p->dim_exprs.empty()) {
      for (auto &de : p->dim_exprs) {
        p->dims.push_back(
            dynamic_cast<ExpAST *>(de.get())->EvalConst(symtab));
      }
    }
    std::string pname = symtab.alloc_name(p->ident);

    if (p->is_array) {
      // Array param: allocate pointer storage
      std::string ty = "i32";
      for (auto it = p->dims.rbegin(); it != p->dims.rend(); ++it) {
        ty = "[" + ty + ", " + std::to_string(*it) + "]";
      }
      ty = "*" + ty;
      os << "  " << pname << " = alloc " << ty << "\n";
      os << "  store " << param_ir_names[i] << ", " << pname << "\n";
      symtab.insert(p->ident, {SymbolEntry::VAR, 0, pname, false,
                               p->dims, true});  // is_ptr=true
    } else {
      os << "  " << pname << " = alloc i32\n";
      os << "  store " << param_ir_names[i] << ", " << pname << "\n";
      symtab.insert(p->ident, {SymbolEntry::VAR, 0, pname});
    }
  }

  std::stringstream body_ss;
  auto result = block->DumpIR(body_ss, counter, symtab);
  symtab.exit_scope();
  os << symtab.take_pending_allocs();
  os << body_ss.str();
  if (result.empty() && !is_void) {
    os << "  ret 0\n";
  } else if (result.empty() && is_void) {
    os << "  ret\n";
  }
  os << "}\n";
  return "";
}

// ============================================================
// CompUnitAST
// ============================================================

inline void CompUnitAST::Dump() const {
  std::cout << "CompUnitAST { ";
  for (auto &item : items) {
    item->Dump();
    std::cout << " ";
  }
  std::cout << " }";
}

inline std::string CompUnitAST::DumpIR(std::ostream &os, int &counter,
                                        SymbolTable &symtab) const {
  os << "decl @getint(): i32\n"
     << "decl @getch(): i32\n"
     << "decl @getarray(*i32): i32\n"
     << "decl @putint(i32)\n"
     << "decl @putch(i32)\n"
     << "decl @putarray(i32, *i32)\n"
     << "decl @starttime()\n"
     << "decl @stoptime()\n\n";
  symtab.insert("getint", {SymbolEntry::FUNC, 0, "", false});
  symtab.insert("getch", {SymbolEntry::FUNC, 0, "", false});
  symtab.insert("getarray", {SymbolEntry::FUNC, 0, "", false});
  symtab.insert("putint", {SymbolEntry::FUNC, 0, "", true});
  symtab.insert("putch", {SymbolEntry::FUNC, 0, "", true});
  symtab.insert("putarray", {SymbolEntry::FUNC, 0, "", true});
  symtab.insert("starttime", {SymbolEntry::FUNC, 0, "", true});
  symtab.insert("stoptime", {SymbolEntry::FUNC, 0, "", true});

  for (auto &item : items) {
    item->DumpIR(os, counter, symtab);
  }
  return "";
}
