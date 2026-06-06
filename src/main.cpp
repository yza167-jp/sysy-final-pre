#include <cassert>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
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

  // 先生成 Koopa IR 文本字符串，再做一个保守 DCE pass：
  // - AST 生成期已经做常量折叠与常量分支剪枝；
  // - 文本级 DCE 迭代删除未被使用的无副作用 SSA 指令；
  // - 不删除 call/store/br/jump/ret，避免改变可见副作用和控制流语义。
  stringstream ss;
  ast->DumpIR(ss, counter, symtab);
  string ir = RemoveUnusedPureInstrs(ss.str());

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
