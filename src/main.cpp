#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>

#include "ast.h"
#include "codegen.h"

using namespace std;

extern FILE *yyin;
extern int yyparse(unique_ptr<BaseAST> &ast);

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

  if (string(mode) == "-riscv") {
    // 先生成 Koopa IR 文本字符串
    stringstream ss;
    ast->DumpIR(ss, counter, symtab);
    string ir = ss.str();

    // Self-selected mid-end optimization (侧重中端, lec1 实践第二条):
    // Expression-level constant folding and const branch simplification
    // (plus DCE of skipped dead branches) are performed during DumpIR.
    // This produces smaller/faster IR for const expressions and const if/while(0).
    // The resulting IR (with opts) is fed to libkoopa + RISC-V codegen.
    ofstream ofs(output);
    GenerateRiscv(ir, ofs);
  } else {
    // -koopa 模式: 遍历 AST, 直接输出 Koopa IR (已包含中端折叠优化)
    ofstream ofs(output);
    ast->DumpIR(ofs, counter, symtab);
  }

  return 0;
}
