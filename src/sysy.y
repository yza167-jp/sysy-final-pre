%code requires {
  #include <memory>
  #include <string>
}

%{

#include <iostream>
#include <memory>
#include <string>

#include "ast.h"

int yylex();
void yyerror(std::unique_ptr<BaseAST> &ast, const char *s);

using namespace std;

%}

%parse-param { std::unique_ptr<BaseAST> &ast }

%union {
  std::string *str_val;
  int int_val;
  BaseAST *ast_val;
}

%token INT RETURN CONST IF ELSE WHILE BREAK CONTINUE VOID
%token <str_val> IDENT
%token <int_val> INT_CONST
%token LE GE EQ NE AND OR

%type <ast_val> CompUnit FuncDef Block BlockItemList BlockItem
%type <ast_val> FuncFParams FuncFParam FuncRParams
%type <ast_val> Stmt MatchedStmt OpenStmt OtherStmt
%type <ast_val> Exp LOrExp LAndExp EqExp RelExp AddExp MulExp UnaryExp PrimaryExp
%type <ast_val> Decl ConstDecl VarDecl ConstDefList VarDefList ConstDef VarDef LVal
%type <ast_val> ConstInitVal InitVal ConstInitValList InitValList
%type <ast_val> ArrayDims ConstExp
%type <int_val> UnaryOp

%%

CompUnit
  : /* empty */ {
    auto comp_unit = make_unique<CompUnitAST>();
    ast = std::move(comp_unit);
    $$ = ast.get();
  }
  | CompUnit Decl {
    dynamic_cast<CompUnitAST *>(ast.get())->items.push_back(unique_ptr<BaseAST>($2));
    $$ = $1;
  }
  | CompUnit FuncDef {
    dynamic_cast<CompUnitAST *>(ast.get())->items.push_back(unique_ptr<BaseAST>($2));
    $$ = $1;
  }
  ;

FuncDef
  : INT IDENT '(' ')' Block {
    auto ast = new FuncDefAST();
    auto ft = new FuncTypeAST();
    ft->type = "int";
    ast->func_type = unique_ptr<BaseAST>(ft);
    ast->ident = *unique_ptr<string>($2);
    ast->block = unique_ptr<BaseAST>($5);
    $$ = ast;
  }
  | INT IDENT '(' FuncFParams ')' Block {
    auto ast = new FuncDefAST();
    auto ft = new FuncTypeAST();
    ft->type = "int";
    ast->func_type = unique_ptr<BaseAST>(ft);
    ast->ident = *unique_ptr<string>($2);
    auto holder = unique_ptr<BaseAST>($4);
    ast->params = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    ast->block = unique_ptr<BaseAST>($6);
    $$ = ast;
  }
  | VOID IDENT '(' ')' Block {
    auto ast = new FuncDefAST();
    auto ft = new FuncTypeAST();
    ft->type = "void";
    ast->func_type = unique_ptr<BaseAST>(ft);
    ast->ident = *unique_ptr<string>($2);
    ast->block = unique_ptr<BaseAST>($5);
    $$ = ast;
  }
  | VOID IDENT '(' FuncFParams ')' Block {
    auto ast = new FuncDefAST();
    auto ft = new FuncTypeAST();
    ft->type = "void";
    ast->func_type = unique_ptr<BaseAST>(ft);
    ast->ident = *unique_ptr<string>($2);
    auto holder = unique_ptr<BaseAST>($4);
    ast->params = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    ast->block = unique_ptr<BaseAST>($6);
    $$ = ast;
  }
  ;

FuncFParams
  : FuncFParam {
    auto holder = new FuncParamsAST();
    holder->params.push_back(unique_ptr<BaseAST>($1));
    $$ = holder;
  }
  | FuncFParams ',' FuncFParam {
    dynamic_cast<FuncParamsAST *>($1)->params.push_back(unique_ptr<BaseAST>($3));
    $$ = $1;
  }
  ;

FuncFParam
  : INT IDENT {
    auto ast = new FuncParamAST();
    ast->ident = *unique_ptr<string>($2);
    $$ = ast;
  }
  | INT IDENT '[' ']' ArrayDims {
    auto ast = new FuncParamAST();
    ast->ident = *unique_ptr<string>($2);
    ast->is_array = true;
    auto holder = unique_ptr<BaseAST>($5);
    ast->dim_exprs = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    $$ = ast;
  }
  ;

ConstExp
  : Exp { $$ = $1; }
  ;

// ============================================================
// Block
// ============================================================

Block
  : '{' BlockItemList '}' { $$ = $2; }
  ;

BlockItemList
  : /* empty */ { $$ = new BlockAST(); }
  | BlockItemList BlockItem {
    dynamic_cast<BlockAST *>($1)->items.push_back(unique_ptr<BaseAST>($2));
    $$ = $1;
  }
  ;

BlockItem
  : Decl { $$ = $1; }
  | Stmt { $$ = $1; }
  ;

// ============================================================
// Statements
// ============================================================

Stmt
  : MatchedStmt { $$ = $1; }
  | OpenStmt { $$ = $1; }
  ;

MatchedStmt
  : IF '(' Exp ')' MatchedStmt ELSE MatchedStmt {
    auto ast = new IfStmtAST();
    ast->cond = unique_ptr<BaseAST>($3);
    ast->then_stmt = unique_ptr<BaseAST>($5);
    ast->else_stmt = unique_ptr<BaseAST>($7);
    $$ = ast;
  }
  | WHILE '(' Exp ')' MatchedStmt {
    auto ast = new WhileStmtAST();
    ast->cond = unique_ptr<BaseAST>($3);
    ast->body = unique_ptr<BaseAST>($5);
    $$ = ast;
  }
  | OtherStmt { $$ = $1; }
  ;

OpenStmt
  : IF '(' Exp ')' Stmt {
    auto ast = new IfStmtAST();
    ast->cond = unique_ptr<BaseAST>($3);
    ast->then_stmt = unique_ptr<BaseAST>($5);
    ast->else_stmt = nullptr;
    $$ = ast;
  }
  | IF '(' Exp ')' MatchedStmt ELSE OpenStmt {
    auto ast = new IfStmtAST();
    ast->cond = unique_ptr<BaseAST>($3);
    ast->then_stmt = unique_ptr<BaseAST>($5);
    ast->else_stmt = unique_ptr<BaseAST>($7);
    $$ = ast;
  }
  | WHILE '(' Exp ')' OpenStmt {
    auto ast = new WhileStmtAST();
    ast->cond = unique_ptr<BaseAST>($3);
    ast->body = unique_ptr<BaseAST>($5);
    $$ = ast;
  }
  ;

OtherStmt
  : RETURN Exp ';' {
    auto ast = new StmtAST();
    ast->kind = StmtAST::RETURN;
    ast->exp = unique_ptr<BaseAST>($2);
    $$ = ast;
  }
  | RETURN ';' {
    auto ast = new StmtAST();
    ast->kind = StmtAST::RETURN;
    ast->exp = nullptr;
    $$ = ast;
  }
  | LVal '=' Exp ';' {
    auto ast = new StmtAST();
    ast->kind = StmtAST::ASSIGN;
    auto lval = unique_ptr<BaseAST>($1);
    auto lval_exp = dynamic_cast<ExpAST *>(lval.get());
    ast->lval_ident = lval_exp->ident;
    ast->lval_indices = std::move(lval_exp->indices);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  | Exp ';' {
    auto ast = new StmtAST();
    ast->kind = StmtAST::EXP;
    ast->exp = unique_ptr<BaseAST>($1);
    $$ = ast;
  }
  | ';' {
    auto ast = new StmtAST();
    ast->kind = StmtAST::EMPTY;
    $$ = ast;
  }
  | BREAK ';' {
    auto ast = new StmtAST();
    ast->kind = StmtAST::BREAK;
    $$ = ast;
  }
  | CONTINUE ';' {
    auto ast = new StmtAST();
    ast->kind = StmtAST::CONTINUE;
    $$ = ast;
  }
  | Block {
    $$ = $1;
  }
  ;

// ============================================================
// Declarations
// ============================================================

Decl
  : ConstDecl { $$ = $1; }
  | VarDecl  { $$ = $1; }
  ;

ConstDecl
  : CONST INT ConstDefList ';' { $$ = $3; }
  ;

ConstDefList
  : ConstDef {
    auto ast = new DeclAST();
    ast->is_const = true;
    ast->defs.push_back(unique_ptr<BaseAST>($1));
    $$ = ast;
  }
  | ConstDefList ',' ConstDef {
    auto ast = dynamic_cast<DeclAST *>($1);
    ast->defs.push_back(unique_ptr<BaseAST>($3));
    $$ = ast;
  }
  ;

ConstDef
  : IDENT ArrayDims '=' ConstInitVal {
    auto ast = new ConstDefAST();
    ast->ident = *unique_ptr<string>($1);
    auto holder = unique_ptr<BaseAST>($2);
    ast->dim_exprs = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    ast->init = unique_ptr<BaseAST>($4);
    $$ = ast;
  }
  ;

ConstInitVal
  : ConstExp {
    auto ast = new InitValAST();
    ast->is_list = false;
    ast->exp = unique_ptr<BaseAST>($1);
    $$ = ast;
  }
  | '{' '}' {
    auto ast = new InitValAST();
    ast->is_list = true;
    $$ = ast;
  }
  | '{' ConstInitValList '}' {
    auto ast = new InitValAST();
    ast->is_list = true;
    auto holder = unique_ptr<BaseAST>($2);
    ast->items = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    $$ = ast;
  }
  ;

ConstInitValList
  : ConstInitVal {
    auto holder = new FuncParamsAST();
    holder->params.push_back(unique_ptr<BaseAST>($1));
    $$ = holder;
  }
  | ConstInitValList ',' ConstInitVal {
    dynamic_cast<FuncParamsAST *>($1)->params.push_back(unique_ptr<BaseAST>($3));
    $$ = $1;
  }
  ;

VarDecl
  : INT VarDefList ';' { $$ = $2; }
  ;

VarDefList
  : VarDef {
    auto ast = new DeclAST();
    ast->is_const = false;
    ast->defs.push_back(unique_ptr<BaseAST>($1));
    $$ = ast;
  }
  | VarDefList ',' VarDef {
    auto ast = dynamic_cast<DeclAST *>($1);
    ast->defs.push_back(unique_ptr<BaseAST>($3));
    $$ = ast;
  }
  ;

VarDef
  : IDENT ArrayDims {
    auto ast = new VarDefAST();
    ast->ident = *unique_ptr<string>($1);
    auto holder = unique_ptr<BaseAST>($2);
    ast->dim_exprs = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    ast->has_init = false;
    $$ = ast;
  }
  | IDENT ArrayDims '=' InitVal {
    auto ast = new VarDefAST();
    ast->ident = *unique_ptr<string>($1);
    auto holder = unique_ptr<BaseAST>($2);
    ast->dim_exprs = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    ast->has_init = true;
    ast->init = unique_ptr<BaseAST>($4);
    $$ = ast;
  }
  ;

ArrayDims
  : /* empty */ {
    $$ = new FuncParamsAST();
  }
  | ArrayDims '[' ConstExp ']' {
    dynamic_cast<FuncParamsAST *>($1)->params.push_back(unique_ptr<BaseAST>($3));
    $$ = $1;
  }
  ;

InitVal
  : Exp {
    auto ast = new InitValAST();
    ast->is_list = false;
    ast->exp = unique_ptr<BaseAST>($1);
    $$ = ast;
  }
  | '{' '}' {
    auto ast = new InitValAST();
    ast->is_list = true;
    $$ = ast;
  }
  | '{' InitValList '}' {
    auto ast = new InitValAST();
    ast->is_list = true;
    auto holder = unique_ptr<BaseAST>($2);
    ast->items = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    $$ = ast;
  }
  ;

InitValList
  : InitVal {
    auto holder = new FuncParamsAST();
    holder->params.push_back(unique_ptr<BaseAST>($1));
    $$ = holder;
  }
  | InitValList ',' InitVal {
    dynamic_cast<FuncParamsAST *>($1)->params.push_back(unique_ptr<BaseAST>($3));
    $$ = $1;
  }
  ;

// ============================================================
// Expressions
// ============================================================

Exp
  : LOrExp { $$ = $1; }
  ;

LOrExp
  : LAndExp { $$ = $1; }
  | LOrExp OR LAndExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::OR;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  ;

LAndExp
  : EqExp { $$ = $1; }
  | LAndExp AND EqExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::AND;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  ;

EqExp
  : RelExp { $$ = $1; }
  | EqExp EQ RelExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::EQ;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  | EqExp NE RelExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::NE;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  ;

RelExp
  : AddExp { $$ = $1; }
  | RelExp '<' AddExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::LT;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  | RelExp '>' AddExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::GT;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  | RelExp LE AddExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::LE;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  | RelExp GE AddExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::GE;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  ;

AddExp
  : MulExp { $$ = $1; }
  | AddExp '+' MulExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::ADD;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  | AddExp '-' MulExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::SUB;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  ;

MulExp
  : UnaryExp { $$ = $1; }
  | MulExp '*' UnaryExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::MUL;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  | MulExp '/' UnaryExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::DIV;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  | MulExp '%' UnaryExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::BINARY;
    ast->bop = BinaryOp::MOD;
    ast->lhs = unique_ptr<BaseAST>($1);
    ast->rhs = unique_ptr<BaseAST>($3);
    $$ = ast;
  }
  ;

UnaryExp
  : PrimaryExp { $$ = $1; }
  | IDENT '(' ')' {
    auto ast = new ExpAST();
    ast->kind = ExpAST::CALL;
    ast->ident = *unique_ptr<string>($1);
    $$ = ast;
  }
  | IDENT '(' FuncRParams ')' {
    auto ast = new ExpAST();
    ast->kind = ExpAST::CALL;
    ast->ident = *unique_ptr<string>($1);
    auto holder = unique_ptr<BaseAST>($3);
    ast->args = std::move(dynamic_cast<FuncParamsAST *>(holder.get())->params);
    $$ = ast;
  }
  | UnaryOp UnaryExp {
    auto ast = new ExpAST();
    ast->kind = ExpAST::UNARY;
    ast->uop = static_cast<UnaryOp>($1);
    ast->operand = unique_ptr<BaseAST>($2);
    $$ = ast;
  }
  ;

FuncRParams
  : Exp {
    auto holder = new FuncParamsAST();
    holder->params.push_back(unique_ptr<BaseAST>($1));
    $$ = holder;
  }
  | FuncRParams ',' Exp {
    dynamic_cast<FuncParamsAST *>($1)->params.push_back(unique_ptr<BaseAST>($3));
    $$ = $1;
  }
  ;

UnaryOp
  : '+' { $$ = static_cast<int>(UnaryOp::POS); }
  | '-' { $$ = static_cast<int>(UnaryOp::NEG); }
  | '!' { $$ = static_cast<int>(UnaryOp::NOT); }
  ;

PrimaryExp
  : '(' Exp ')' { $$ = $2; }
  | LVal       { $$ = $1; }
  | INT_CONST  {
      auto ast = new ExpAST();
      ast->kind = ExpAST::NUMBER;
      ast->number = $1;
      $$ = ast;
    }
  ;

LVal
  : IDENT {
    auto ast = new ExpAST();
    ast->kind = ExpAST::LVAL;
    ast->ident = *unique_ptr<string>($1);
    $$ = ast;
  }
  | LVal '[' Exp ']' {
    auto ast = dynamic_cast<ExpAST *>($1);
    ast->indices.push_back(unique_ptr<BaseAST>($3));
    $$ = ast;
  }
  ;

%%

void yyerror(unique_ptr<BaseAST> &ast, const char *s) {
  cerr << "error: " << s << endl;
}
