#include <cassert>
#include <cctype>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "ast.h"
#include "codegen.h"

using namespace std;

extern FILE *yyin;
extern int yyparse(unique_ptr<BaseAST> &ast);

namespace {

string TrimLeft(const string &s) {
  size_t i = 0;
  while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
  return s.substr(i);
}

bool IsPureDefOp(const string &op) {
  return op == "alloc" || op == "load" || op == "getptr" ||
         op == "getelemptr" || op == "add" || op == "sub" ||
         op == "mul" || op == "div" || op == "mod" || op == "eq" ||
         op == "ne" || op == "lt" || op == "gt" || op == "le" ||
         op == "ge";
}

string PureDefName(const string &line) {
  string trimmed = TrimLeft(line);
  if (trimmed.empty() || trimmed[0] != '%') return "";

  size_t eq = trimmed.find(" = ");
  if (eq == string::npos) return "";

  string name = trimmed.substr(0, eq);
  string rhs = trimmed.substr(eq + 3);
  size_t op_end = 0;
  while (op_end < rhs.size() &&
         !std::isspace(static_cast<unsigned char>(rhs[op_end]))) {
    ++op_end;
  }
  string op = rhs.substr(0, op_end);
  return IsPureDefOp(op) ? name : "";
}

bool IsNameTail(char ch) {
  return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_';
}

bool ContainsIRName(const string &text, const string &name) {
  size_t pos = text.find(name);
  while (pos != string::npos) {
    size_t next = pos + name.size();
    if (next >= text.size() || !IsNameTail(text[next])) {
      return true;
    }
    pos = text.find(name, pos + 1);
  }
  return false;
}

bool HasUse(const vector<string> &lines, const string &name, size_t def_idx) {
  for (size_t i = 0; i < lines.size(); ++i) {
    string text = lines[i];
    if (i == def_idx) {
      size_t eq = text.find(" = ");
      text = (eq == string::npos) ? "" : text.substr(eq + 3);
    }
    if (ContainsIRName(text, name)) return true;
  }
  return false;
}

string Trim(const string &s) {
  size_t begin = 0;
  while (begin < s.size() &&
         std::isspace(static_cast<unsigned char>(s[begin]))) {
    ++begin;
  }
  size_t end = s.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(s[end - 1]))) {
    --end;
  }
  return s.substr(begin, end - begin);
}

bool StartsWith(const string &s, const string &prefix) {
  return s.rfind(prefix, 0) == 0;
}

bool IsIntegerLiteral(const string &s) {
  if (s.empty()) return false;
  size_t i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
  if (i >= s.size()) return false;
  for (; i < s.size(); ++i) {
    if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
  }
  return true;
}

optional<int> ParseIntegerLiteral(const string &s) {
  string t = Trim(s);
  if (!IsIntegerLiteral(t)) return nullopt;
  try {
    return std::stoi(t);
  } catch (...) {
    return nullopt;
  }
}

vector<string> SplitCommaList(const string &s) {
  vector<string> parts;
  string cur;
  int paren_depth = 0;
  int brace_depth = 0;
  for (char ch : s) {
    if (ch == '(') ++paren_depth;
    if (ch == ')') --paren_depth;
    if (ch == '{') ++brace_depth;
    if (ch == '}') --brace_depth;
    if (ch == ',' && paren_depth == 0 && brace_depth == 0) {
      parts.push_back(Trim(cur));
      cur.clear();
    } else {
      cur.push_back(ch);
    }
  }
  if (!cur.empty() || !parts.empty()) parts.push_back(Trim(cur));
  return parts;
}

struct DefLine {
  string indent;
  string lhs;
  string op;
  string rest;
};

optional<DefLine> ParseDefLine(const string &line) {
  size_t first = line.find_first_not_of(" \t");
  if (first == string::npos || line[first] != '%') return nullopt;
  size_t eq = line.find(" = ", first);
  if (eq == string::npos) return nullopt;

  DefLine def;
  def.indent = line.substr(0, first);
  def.lhs = line.substr(first, eq - first);

  string rhs = line.substr(eq + 3);
  size_t op_begin = rhs.find_first_not_of(" \t");
  if (op_begin == string::npos) return nullopt;
  size_t op_end = op_begin;
  while (op_end < rhs.size() &&
         !std::isspace(static_cast<unsigned char>(rhs[op_end]))) {
    ++op_end;
  }
  def.op = rhs.substr(op_begin, op_end - op_begin);
  def.rest = Trim(rhs.substr(op_end));
  return def;
}

struct ConstEnv {
  map<string, int> value_consts;   // SSA value -> integer constant.
  map<string, int> memory_consts;  // scalar alloc pointer -> stored constant.
};

bool operator==(const ConstEnv &a, const ConstEnv &b) {
  return a.value_consts == b.value_consts &&
         a.memory_consts == b.memory_consts;
}

bool operator!=(const ConstEnv &a, const ConstEnv &b) {
  return !(a == b);
}

map<string, int> MergeConstMap(const map<string, int> &a,
                               const map<string, int> &b) {
  map<string, int> merged;
  for (const auto &[name, value] : a) {
    auto it = b.find(name);
    if (it != b.end() && it->second == value) {
      merged[name] = value;
    }
  }
  return merged;
}

ConstEnv MergeEnv(const ConstEnv &a, const ConstEnv &b) {
  return {MergeConstMap(a.value_consts, b.value_consts),
          MergeConstMap(a.memory_consts, b.memory_consts)};
}

optional<int> LookupConstOperand(const string &operand, const ConstEnv &env) {
  string t = Trim(operand);
  if (auto literal = ParseIntegerLiteral(t)) return literal;
  auto it = env.value_consts.find(t);
  if (it != env.value_consts.end()) return it->second;
  return nullopt;
}

optional<int> EvalBinaryOp(const string &op, int lhs, int rhs) {
  if (op == "add") return lhs + rhs;
  if (op == "sub") return lhs - rhs;
  if (op == "mul") return lhs * rhs;
  if (op == "div") {
    if (rhs == 0) return nullopt;
    return lhs / rhs;
  }
  if (op == "mod") {
    if (rhs == 0) return nullopt;
    return lhs % rhs;
  }
  if (op == "eq") return lhs == rhs;
  if (op == "ne") return lhs != rhs;
  if (op == "lt") return lhs < rhs;
  if (op == "gt") return lhs > rhs;
  if (op == "le") return lhs <= rhs;
  if (op == "ge") return lhs >= rhs;
  return nullopt;
}

bool IsFoldableBinaryOp(const string &op) {
  return op == "add" || op == "sub" || op == "mul" || op == "div" ||
         op == "mod" || op == "eq" || op == "ne" || op == "lt" ||
         op == "gt" || op == "le" || op == "ge";
}

optional<int> EvalDefConst(const DefLine &def, const ConstEnv &env,
                           const set<string> &scalar_allocs) {
  if (def.op == "load") {
    string ptr = Trim(def.rest);
    if (scalar_allocs.count(ptr)) {
      auto it = env.memory_consts.find(ptr);
      if (it != env.memory_consts.end()) return it->second;
    }
    return nullopt;
  }

  if (IsFoldableBinaryOp(def.op)) {
    auto args = SplitCommaList(def.rest);
    if (args.size() != 2) return nullopt;
    auto lhs = LookupConstOperand(args[0], env);
    auto rhs = LookupConstOperand(args[1], env);
    if (!lhs || !rhs) return nullopt;
    return EvalBinaryOp(def.op, *lhs, *rhs);
  }

  return nullopt;
}

string SubstituteConstsInText(const string &text, const ConstEnv &env) {
  string out;
  for (size_t i = 0; i < text.size();) {
    if (text[i] == '%') {
      size_t j = i + 1;
      while (j < text.size() && IsNameTail(text[j])) ++j;
      string name = text.substr(i, j - i);
      auto it = env.value_consts.find(name);
      if (it != env.value_consts.end()) {
        out += std::to_string(it->second);
      } else {
        out += name;
      }
      i = j;
    } else {
      out.push_back(text[i]);
      ++i;
    }
  }
  return out;
}

string SubstituteConstsInLine(const string &line, const ConstEnv &env) {
  auto def = ParseDefLine(line);
  if (!def) return SubstituteConstsInText(line, env);
  return def->indent + def->lhs + " = " +
         SubstituteConstsInText(def->op + " " + def->rest, env);
}

optional<string> ScalarAllocName(const string &line) {
  auto def = ParseDefLine(line);
  if (!def || def->op != "alloc") return nullopt;
  if (Trim(def->rest) == "i32") return def->lhs;
  return nullopt;
}

void TransferInstruction(const string &line, ConstEnv &env,
                         const set<string> &scalar_allocs) {
  string trimmed = Trim(line);
  if (trimmed.empty()) return;

  auto def = ParseDefLine(line);
  if (def) {
    env.value_consts.erase(def->lhs);
    if (def->op == "call") {
      env.memory_consts.clear();
      return;
    }
    if (auto folded = EvalDefConst(*def, env, scalar_allocs)) {
      env.value_consts[def->lhs] = *folded;
    }
    return;
  }

  if (StartsWith(trimmed, "store ")) {
    auto args = SplitCommaList(trimmed.substr(6));
    if (args.size() == 2) {
      string ptr = Trim(args[1]);
      if (scalar_allocs.count(ptr)) {
        auto value = LookupConstOperand(args[0], env);
        if (value) {
          env.memory_consts[ptr] = *value;
        } else {
          env.memory_consts.erase(ptr);
        }
      }
    }
    return;
  }

  if (StartsWith(trimmed, "call ")) {
    env.memory_consts.clear();
  }
}

struct BasicBlockIR {
  string label;
  string label_line;
  vector<string> instrs;
};

vector<string> SuccessorsForBlock(const BasicBlockIR &block,
                                  const ConstEnv &env) {
  vector<string> successors;
  if (block.instrs.empty()) return successors;

  string trimmed = Trim(block.instrs.back());
  if (StartsWith(trimmed, "jump ")) {
    successors.push_back(Trim(trimmed.substr(5)));
    return successors;
  }
  if (StartsWith(trimmed, "br ")) {
    auto args = SplitCommaList(trimmed.substr(3));
    if (args.size() != 3) return successors;
    auto cond = LookupConstOperand(args[0], env);
    if (cond) {
      successors.push_back(*cond != 0 ? Trim(args[1]) : Trim(args[2]));
    } else {
      successors.push_back(Trim(args[1]));
      successors.push_back(Trim(args[2]));
    }
  }
  return successors;
}

ConstEnv TransferBlock(const BasicBlockIR &block, ConstEnv env,
                       const set<string> &scalar_allocs) {
  for (const auto &line : block.instrs) {
    string trimmed = Trim(line);
    if (StartsWith(trimmed, "br ") || StartsWith(trimmed, "jump ") ||
        StartsWith(trimmed, "ret")) {
      break;
    }
    TransferInstruction(line, env, scalar_allocs);
  }
  return env;
}

vector<string> EmitOptimizedBlock(const BasicBlockIR &block, ConstEnv env,
                                  const set<string> &scalar_allocs) {
  vector<string> emitted;
  emitted.push_back(block.label_line);

  for (const auto &line : block.instrs) {
    string trimmed = Trim(line);
    if (StartsWith(trimmed, "br ")) {
      auto args = SplitCommaList(trimmed.substr(3));
      if (args.size() == 3) {
        auto cond = LookupConstOperand(args[0], env);
        string indent = line.substr(0, line.find_first_not_of(" \t"));
        if (cond) {
          emitted.push_back(indent + "jump " +
                            (*cond != 0 ? Trim(args[1]) : Trim(args[2])));
        } else {
          emitted.push_back(indent + "br " + SubstituteConstsInText(args[0], env) +
                            ", " + Trim(args[1]) + ", " + Trim(args[2]));
        }
      } else {
        emitted.push_back(SubstituteConstsInLine(line, env));
      }
      continue;
    }

    emitted.push_back(SubstituteConstsInLine(line, env));

    if (StartsWith(trimmed, "jump ") || StartsWith(trimmed, "ret")) {
      continue;
    }
    TransferInstruction(line, env, scalar_allocs);
  }

  return emitted;
}

bool IsLabelLine(const string &line) {
  string trimmed = Trim(line);
  return !trimmed.empty() && trimmed[0] == '%' && trimmed.back() == ':';
}

string LabelNameFromLine(const string &line) {
  string trimmed = Trim(line);
  return trimmed.substr(0, trimmed.size() - 1);
}

set<string> CollectScalarAllocs(const vector<BasicBlockIR> &blocks) {
  set<string> scalar_allocs;
  for (const auto &block : blocks) {
    for (const auto &line : block.instrs) {
      if (auto name = ScalarAllocName(line)) scalar_allocs.insert(*name);
    }
  }
  return scalar_allocs;
}

vector<string> OptimizeFunctionSparseConstants(const vector<string> &func_lines) {
  if (func_lines.size() < 3) return func_lines;

  vector<string> prefix;
  vector<BasicBlockIR> blocks;
  for (size_t i = 1; i + 1 < func_lines.size(); ++i) {
    const string &line = func_lines[i];
    if (IsLabelLine(line)) {
      blocks.push_back({LabelNameFromLine(line), line, {}});
    } else if (!blocks.empty()) {
      blocks.back().instrs.push_back(line);
    } else {
      prefix.push_back(line);
    }
  }

  if (blocks.empty()) return func_lines;

  set<string> scalar_allocs = CollectScalarAllocs(blocks);
  map<string, size_t> label_to_block;
  for (size_t i = 0; i < blocks.size(); ++i) {
    label_to_block[blocks[i].label] = i;
  }

  vector<ConstEnv> in_env(blocks.size());
  vector<bool> reachable(blocks.size(), false);
  deque<size_t> worklist;
  reachable[0] = true;
  worklist.push_back(0);

  while (!worklist.empty()) {
    size_t idx = worklist.front();
    worklist.pop_front();

    ConstEnv out_env = TransferBlock(blocks[idx], in_env[idx], scalar_allocs);
    vector<string> successors = SuccessorsForBlock(blocks[idx], out_env);

    for (const auto &succ : successors) {
      auto it = label_to_block.find(succ);
      if (it == label_to_block.end()) continue;
      size_t succ_idx = it->second;
      if (!reachable[succ_idx]) {
        reachable[succ_idx] = true;
        in_env[succ_idx] = out_env;
        worklist.push_back(succ_idx);
      } else {
        ConstEnv merged = MergeEnv(in_env[succ_idx], out_env);
        if (merged != in_env[succ_idx]) {
          in_env[succ_idx] = std::move(merged);
          worklist.push_back(succ_idx);
        }
      }
    }
  }

  vector<string> out;
  out.push_back(func_lines.front());
  out.insert(out.end(), prefix.begin(), prefix.end());
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (!reachable[i]) continue;
    vector<string> emitted =
        EmitOptimizedBlock(blocks[i], in_env[i], scalar_allocs);
    out.insert(out.end(), emitted.begin(), emitted.end());
  }
  out.push_back(func_lines.back());
  return out;
}

string PropagateSparseConditionalConstants(const string &ir) {
  vector<string> lines;
  string line;
  stringstream input(ir);
  while (getline(input, line)) lines.push_back(line);

  vector<string> out;
  for (size_t i = 0; i < lines.size();) {
    string trimmed = Trim(lines[i]);
    if (!StartsWith(trimmed, "fun ")) {
      out.push_back(lines[i++]);
      continue;
    }

    vector<string> func_lines;
    func_lines.push_back(lines[i++]);
    while (i < lines.size()) {
      func_lines.push_back(lines[i]);
      if (Trim(lines[i]) == "}") {
        ++i;
        break;
      }
      ++i;
    }

    vector<string> optimized = OptimizeFunctionSparseConstants(func_lines);
    out.insert(out.end(), optimized.begin(), optimized.end());
  }

  stringstream output;
  for (const auto &out_line : out) output << out_line << "\n";
  return output.str();
}

optional<pair<string, string>> ParseStoreLine(const string &line) {
  string trimmed = Trim(line);
  if (!StartsWith(trimmed, "store ")) return nullopt;
  auto args = SplitCommaList(trimmed.substr(6));
  if (args.size() != 2) return nullopt;
  return make_pair(Trim(args[0]), Trim(args[1]));
}

vector<string> RemoveDeadLocalScalarStoresInFunction(
    const vector<string> &func_lines) {
  set<string> candidates;

  for (const auto &line : func_lines) {
    if (auto name = ScalarAllocName(line)) {
      candidates.insert(*name);
    }
  }

  if (candidates.empty()) return func_lines;

  set<string> removable = candidates;
  for (const auto &line : func_lines) {
    auto def = ParseDefLine(line);
    auto store = ParseStoreLine(line);

    for (const auto &name : candidates) {
      if (!ContainsIRName(line, name)) continue;

      bool allowed = false;
      if (def && def->lhs == name && def->op == "alloc") {
        allowed = true;
      } else if (store && store->second == name &&
                 !ContainsIRName(store->first, name)) {
        allowed = true;
      }

      if (!allowed) {
        removable.erase(name);
      }
    }
  }

  if (removable.empty()) return func_lines;

  vector<string> kept;
  kept.reserve(func_lines.size());
  for (const auto &line : func_lines) {
    if (auto name = ScalarAllocName(line)) {
      if (removable.count(*name)) continue;
    }

    if (auto store = ParseStoreLine(line)) {
      if (removable.count(store->second)) continue;
    }

    kept.push_back(line);
  }
  return kept;
}

string RemoveDeadLocalScalarStores(const string &ir) {
  vector<string> lines;
  string line;
  stringstream input(ir);
  while (getline(input, line)) lines.push_back(line);

  vector<string> out;
  for (size_t i = 0; i < lines.size();) {
    string trimmed = Trim(lines[i]);
    if (!StartsWith(trimmed, "fun ")) {
      out.push_back(lines[i++]);
      continue;
    }

    vector<string> func_lines;
    func_lines.push_back(lines[i++]);
    while (i < lines.size()) {
      func_lines.push_back(lines[i]);
      if (Trim(lines[i]) == "}") {
        ++i;
        break;
      }
      ++i;
    }

    vector<string> optimized = RemoveDeadLocalScalarStoresInFunction(func_lines);
    out.insert(out.end(), optimized.begin(), optimized.end());
  }

  stringstream output;
  for (const auto &out_line : out) output << out_line << "\n";
  return output.str();
}

string RemoveUnusedPureInstrs(const string &ir) {
  vector<string> lines;
  string line;
  stringstream input(ir);
  while (getline(input, line)) lines.push_back(line);

  bool changed = true;
  while (changed) {
    changed = false;
    vector<string> kept;
    kept.reserve(lines.size());
    for (size_t i = 0; i < lines.size(); ++i) {
      string def = PureDefName(lines[i]);
      if (!def.empty() && !HasUse(lines, def, i)) {
        changed = true;
        continue;
      }
      kept.push_back(lines[i]);
    }
    lines = std::move(kept);
  }

  stringstream output;
  for (const auto &kept_line : lines) output << kept_line << "\n";
  return output.str();
}

}  // namespace

int main(int argc, const char *argv[]) {
  assert(argc == 5);
  auto mode = argv[1];
  auto input = argv[2];
  auto output = argv[4];

  yyin = fopen(input, "r");
  assert(yyin);

  unique_ptr<BaseAST> ast;
  auto ret = yyparse(ast);
  assert(!ret);

  // 调试: 输出 AST 结构
  ast->Dump();
  cout << endl;

  int counter = 0;
  SymbolTable symtab;
  symtab.enter_scope();  // global scope

  // 先生成 Koopa IR 文本字符串，再做几个保守的中端文本 pass：
  // - AST 生成期已经做常量折叠与常量分支剪枝；
  // - 稀疏条件常量广播在可达基本块上传播标量常量，简化常量 br 并丢弃不可达块；
  // - 第一轮文本级 DCE 删除 SCCP 后失效的 load/纯计算；
  // - 扩展 DCE 删除此时从未读取、未逃逸的局部标量 alloc/store；
  // - 文本级 DCE 迭代删除未被使用的无副作用 SSA 指令；
  // - 不删除 call/br/jump/ret，避免改变可见副作用和控制流语义。
  stringstream ss;
  ast->DumpIR(ss, counter, symtab);
  string ir = RemoveUnusedPureInstrs(
      RemoveDeadLocalScalarStores(
          RemoveUnusedPureInstrs(PropagateSparseConditionalConstants(ss.str()))));

  if (string(mode) == "-riscv") {
    // Self-selected mid-end optimization (侧重中端, lec1 实践第二条):
    // Expression-level constant folding and const branch simplification
    // (plus conservative DCE) are performed before codegen.
    // This produces smaller/faster IR for const expressions and const if/while(0).
    // The resulting IR (with opts) is fed to libkoopa + RISC-V codegen.
    ofstream ofs(output);
    GenerateRiscv(ir, ofs);
  } else {
    // -koopa 模式: 输出已包含中端优化的 Koopa IR
    ofstream ofs(output);
    ofs << ir;
  }

  return 0;
}
