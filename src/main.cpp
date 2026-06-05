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

    // 通过 libkoopa 解析 IR, 生成 RISC-V 汇编
    ofstream ofs(output);
    GenerateRiscv(ir, ofs);
  } else {
    // -koopa 模式: 遍历 AST, 直接输出 Koopa IR
    ofstream ofs(output);
    ast->DumpIR(ofs, counter, symtab);
  }

  return 0;
}
