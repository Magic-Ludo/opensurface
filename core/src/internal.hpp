#pragma once
#include <cmath>
#include <string>
#include <vector>

#include "openui/core.hpp"

namespace openui {

// ───────────────────────────── Lexer ─────────────────────────────

enum class T {
  Num, Str, Ident, Type, State, Func, True, False, Null,
  LParen, RParen, LBrack, RBrack, LBrace, RBrace, Comma, Colon,
  Equals, EqEq, NotEq, Not, Greater, GreaterEq, Less, LessEq, And, Or,
  Dot, Question, Plus, Minus, Star, Slash, Percent, Newline, End
};

struct Token {
  T t = T::End;
  std::string v;  // identifier / string value
  double n = 0;   // number value
  size_t start = 0, end = 0;
};

struct LexResult {
  std::vector<Token> tokens;
  bool unterminatedString = false;
};

LexResult tokenize(std::string_view src);

// Closes an unterminated string and unclosed brackets (language.md, section 4, rule 2).
struct AutoClosed {
  std::string text;
  bool wasIncomplete = false;
};
AutoClosed autoClose(std::string_view input);

// ───────────────────────────── AST ─────────────────────────────

struct Expr;
using ExprP = std::shared_ptr<Expr>;

enum class EK {
  Null, Bool, Num, Str, Ref, State, Array, Object, Call, Func, Unary, Binary, Ternary,
  Member, Index, Assign, Query, Mutation, ActionList
};

struct Expr : std::enable_shared_from_this<Expr> {
  EK k = EK::Null;
  bool b = false;
  double n = 0;
  std::string s;  // Str value, Ref/State name, Call head, Func name, operator, member field
  std::vector<ExprP> args;                          // Array elements, call/Query args
  std::vector<std::pair<std::string, ExprP>> entries;  // Object entries
  ExprP a, b2, c;  // unary: a; binary: a,b2; ternary: a,b2,c; member/index: a (+ b2); assign: b2 value
};

// Where an action step comes from: element `index` of the `count` steps that `expr` evaluates to, with
// the @Each variables that were in scope.
struct ActionSource {
  std::shared_ptr<const Expr> expr;
  std::vector<std::pair<std::string, Value>> loops;
  std::size_t index = 0;
  std::size_t count = 1;
};

enum class SK { Value, State, Query, Mutation };

struct Stmt {
  std::string id;
  SK kind = SK::Value;
  ExprP expr;
};

struct RawStmt {
  std::string id;
  T idType = T::Ident;
  std::vector<Token> tokens;  // expression tokens (newlines removed)
  size_t start = 0;           // offset of the identifier
  bool complete = false;      // ending newline arrived and nothing can extend it
};

std::vector<RawStmt> splitStatements(const std::vector<Token>& toks);
ExprP parseExpression(const std::vector<Token>& toks, bool* ok);
std::vector<Stmt> parseProgram(std::string_view prepared, bool finalize, bool* incomplete);

// ───────────────────────────── JavaScript semantics ─────────────────────────────

std::string jsNumberToString(double d);
double jsStringToNumber(std::string_view s);  // may return NaN
double toNumber(const Value& v);              // spec toNumber: never NaN
bool truthy(const Value& v);
std::string jsToString(const Value& v);       // String(value), null -> "null" (use strOrEmpty for +)
bool looseEquals(const Value& a, const Value& b);
int localeCompare(std::string_view a, std::string_view b);
std::string jsonEscapeFallback(std::string_view s);
void appendUtf8(std::string& out, unsigned cp);
bool isJsBlank(std::string_view s);              // only ECMA-262 white space (incl. Unicode)
std::string_view trimJsSpace(std::string_view s);  // trims ECMA-262 white space (incl. Unicode)
std::string sanitizeUtf8(std::string_view s);    // invalid bytes and lone surrogates become U+FFFD

}  // namespace openui
