// Evaluator, component validation, entry/orphan analysis and the Stream facade
// (language.md sections 2, 3, 6.3, 8).
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <unordered_map>

#include "internal.hpp"

namespace openui {

// ═════════════════════════ Library ═════════════════════════

static std::vector<PropSpec> propsFromSchema(const json& obj) {
  std::vector<PropSpec> out;
  if (!obj.is_object() || !obj.contains("properties")) return out;
  std::set<std::string> req;
  if (obj.contains("required"))
    for (const auto& r : obj["required"]) req.insert(r.get<std::string>());
  for (auto it = obj["properties"].begin(); it != obj["properties"].end(); ++it) {
    PropSpec p;
    p.name = it.key();
    p.schema = it.value();
    p.required = req.count(p.name) > 0;
    out.push_back(std::move(p));
  }
  return out;
}

Library Library::fromJson(const json& spec) {
  Library lib;
  lib.root = spec.value("root", "");
  const json& schema = spec.at("schema");
  lib.defs = schema.value("$defs", json::object());
  if (schema.contains("properties"))
    for (auto it = schema["properties"].begin(); it != schema["properties"].end(); ++it) {
      const std::string& name = it.key();
      if (!lib.defs.contains(name)) continue;
      ComponentSpec c;
      c.name = name;
      c.props = propsFromSchema(lib.defs[name]);
      lib.components[name] = std::move(c);
    }
  auto loadFns = [](const json& group, std::map<std::string, FuncSpec>& dst) {
    if (!group.is_object()) return;
    for (auto it = group.begin(); it != group.end(); ++it) {
      FuncSpec f;
      f.name = it.key();
      f.params = propsFromSchema(it.value().value("params", json::object()));
      f.returns = it.value().value("returns", json::object());
      dst[f.name] = std::move(f);
    }
  };
  if (schema.contains("functions")) loadFns(schema["functions"], lib.functions);
  if (schema.contains("actions")) loadFns(schema["actions"], lib.actions);
  return lib;
}

void Library::setBindable(const std::string& component, const std::string& prop) {
  auto it = components.find(component);
  if (it == components.end()) return;
  for (auto& p : it->second.props)
    if (p.name == prop) p.bindable = true;
}

// ═════════════════════════ Evaluator ═════════════════════════

namespace {

Value omitted() {
  Value v;
  v.omit = true;
  return v;
}

bool isLiteralExpr(const Expr& e) {
  switch (e.k) {
    case EK::Null: case EK::Bool: case EK::Num: case EK::Str: return true;
    case EK::Array:
      for (const auto& a : e.args) if (!isLiteralExpr(*a)) return false;
      return true;
    case EK::Object:
      for (const auto& kv : e.entries) if (!isLiteralExpr(*kv.second)) return false;
      return true;
    default: return false;
  }
}

const Value* pathGet(const Value& v, const std::string& path, Value& tmp) {
  const Value* cur = &v;
  size_t b = 0;
  while (true) {
    size_t dot = path.find('.', b);
    std::string key = path.substr(b, dot == std::string::npos ? std::string::npos : dot - b);
    if (cur->kind == Kind::Obj || cur->kind == Kind::Comp) {
      const Value* nx = cur->get(key);
      if (!nx) { tmp = Value::null(); return &tmp; }
      cur = nx;
    } else {
      tmp = Value::null();
      return &tmp;
    }
    if (dot == std::string::npos) break;
    b = dot + 1;
  }
  return cur;
}

std::string strOrEmpty(const Value& v) { return v.kind == Kind::Null ? std::string() : jsToString(v); }

struct Eval {
  const Library& lib;
  const std::vector<Stmt>& stmts;
  std::unordered_map<std::string, size_t> byName;
  std::map<std::string, Value>& state;
  std::set<std::string> uninitialized;  // declared states whose default has not been computed yet
  bool streaming = false;
  bool defaultsMode = false;
  bool diag = false;  // diagnostic pass: cycles are not reported as unresolved
  const std::map<std::string, Value>* resolved = nullptr;  // host-provided query results / mutation states

  std::vector<std::pair<std::string, Value>> loops;
  std::vector<std::string> resolving;
  std::string site;  // path of the expression being evaluated (Value::site)

  // Appends one element to `site` for the lifetime of the object.
  struct SitePart {
    std::string& s;
    size_t n;
    SitePart(std::string& path, const std::string& part) : s(path), n(path.size()) { s += part; }
    ~SitePart() { s.resize(n); }
  };
  std::string cur;
  size_t evalNodes = 0;
  bool budgetExceeded = false;
  std::vector<Error> errors;
  std::set<std::string> errKeys;
  std::vector<std::string> unresolvedList;
  std::set<std::string> unresolvedSet;

  Eval(const Library& l, const std::vector<Stmt>& s, std::map<std::string, Value>& st) : lib(l), stmts(s), state(st) {
    for (size_t i = 0; i < stmts.size(); ++i) byName[stmts[i].id] = i;
  }

  void err(const std::string& code, const void* node, const std::string& comp = "", const std::string& path = "", size_t sub = 0) {
    // Argument and enum errors are deferred while streaming (L3.15, L8.15):
    // a truncated value may still become valid when the stream ends.
    if (streaming && (code == "type-mismatch" || code == "missing-required" || code == "null-required" ||
                      code == "excess-args" || code == "runtime-error"))
      return;
    std::string key = code + "|" + cur + "|" + comp + "|" + path + "|" + std::to_string(reinterpret_cast<uintptr_t>(node)) + "|" + std::to_string(sub);
    if (!errKeys.insert(key).second) return;
    Error e;
    e.code = code;
    e.statementId = cur;
    e.component = comp;
    e.path = path;
    errors.push_back(std::move(e));
  }

  void addUnresolved(const std::string& name) {
    if (unresolvedSet.insert(name).second) unresolvedList.push_back(name);
  }

  // ───────── references ─────────

  Value evalRef(const std::string& name) {
    for (auto it = loops.rbegin(); it != loops.rend(); ++it)
      if (it->first == name) return it->second;
    auto f = byName.find(name);
    if (f == byName.end()) {
      addUnresolved(name);
      Value v;
      v.unresolved = true;
      return v;
    }
    const Stmt& s = stmts[f->second];
    if (defaultsMode && (s.kind == SK::Query || s.kind == SK::Mutation)) return Value::null();  // a query result reads null in a default (L5.3)
    if (resolving.size() >= kMaxRefChain) {  // a long reference chain degrades to unresolved (K3)
      addUnresolved(name);
      Value v;
      v.unresolved = true;
      return v;
    }
    if (s.kind == SK::Query || s.kind == SK::Mutation) {
      if (resolved) {
        auto r = resolved->find(name);
        if (r != resolved->end()) return r->second;
      }
    }
    if (s.kind == SK::Query) {
      const Expr& q = *s.expr;
      return q.args.size() >= 3 ? eval(*q.args[2], false) : Value::null();
    }
    if (s.kind == SK::Mutation) {
      Value o = Value::object();
      o.set("status", Value::str("idle"));
      o.set("data", Value::null());
      o.set("error", Value::null());
      return o;
    }
    if (s.kind == SK::State) return Value::null();
    if (std::find(resolving.begin(), resolving.end(), name) != resolving.end()) {
      if (!diag) addUnresolved(name);
      Value v;
      v.unresolved = true;
      return v;
    }
    resolving.push_back(name);
    std::string saved = cur;
    cur = name;
    SitePart part(site, "~" + name);
    Value v = eval(*s.expr, false);
    cur = saved;
    resolving.pop_back();
    if (v.kind == Kind::Comp && v.origin.empty()) v.origin = name;  // the statement that produced it
    return v;
  }

  // ───────── expressions ─────────

  Value eval(const Expr& e, bool valuePos) {
    if (++evalNodes > kMaxEvalNodes) {  // node budget: stop cleanly instead of exploding (K6)
      if (!budgetExceeded) {
        budgetExceeded = true;
        err("runtime-error", &e);
      }
      return omitted();
    }
    switch (e.k) {
      case EK::Null: return Value::null();
      case EK::Bool: return Value::boolean(e.b);
      case EK::Num: return Value::number(e.n);
      case EK::Str: return Value::str(e.s);
      case EK::Ref: return evalRef(e.s);
      case EK::State: return evalState(e.s);
      case EK::Array: {
        Value a = Value::array();
        size_t at = 0;
        for (const auto& el : e.args) {
          SitePart part(site, "." + std::to_string(at++));
          Value v = eval(*el, true);
          if (v.omit) continue;
          if (el->k == EK::Ref && v.unresolved) continue;
          a.arr->push_back(std::move(v));
        }
        return a;
      }
      case EK::Object: {
        Value o = Value::object();
        for (const auto& kv : e.entries) {
          Value v = eval(*kv.second, false);
          v.unresolved = false;
          o.set(kv.first, std::move(v));
        }
        return o;
      }
      case EK::Call: return evalCall(e, valuePos);
      case EK::Func: return evalFunc(e);
      case EK::ActionList: return evalActionList(e);
      case EK::Query:
      case EK::Mutation:
        if (valuePos) {
          err("inline-reserved", &e);
          return omitted();
        }
        return Value::null();
      case EK::Unary: {
        Value a = eval(*e.a, false);
        if (e.s == "!") return Value::boolean(!truthy(a));
        double d = -toNumber(a);
        return Value::number(d == 0 ? 0 : d);
      }
      case EK::Binary: return evalBinary(e);
      case EK::Ternary: {
        Value c = eval(*e.a, false);
        // A Query or Mutation in a ternary branch is a computed value: null, no error (L2.3).
        Value r = truthy(c) ? eval(*e.b2, false) : eval(*e.c, false);
        return r;
      }
      case EK::Member: {
        Value base = eval(*e.a, false);
        if (base.unresolved) {  // keep the flag so streaming required checks stay silent (L2.8)
          Value v;
          v.unresolved = true;
          return v;
        }
        return member(base, e.s);
      }
      case EK::Index: {
        Value base = eval(*e.a, false);
        if (base.unresolved) {
          Value v;
          v.unresolved = true;
          return v;
        }
        Value idx = eval(*e.b2, false);
        return index(base, idx);
      }
      case EK::Assign: {
        Value v = eval(*e.b2, false);
        state[e.s] = v;
        return v;
      }
    }
    return Value::null();
  }

  Value evalState(const std::string& name) {
    if (defaultsMode && uninitialized.count(name)) return Value::null();
    auto it = state.find(name);
    if (it != state.end()) return it->second;
    if (!defaultsMode) state[name] = Value::null();  // undeclared: declared automatically with null
    return Value::null();
  }

  Value member(const Value& base, const std::string& field) {
    if (base.kind == Kind::Arr) {
      if (field == "length") return Value::number(static_cast<double>(base.arr->size()));
      Value out = Value::array();
      for (const auto& el : *base.arr) {
        const Value* f = nullptr;
        if (el.kind == Kind::Obj || el.kind == Kind::Comp) f = el.get(field);
        else if (el.kind == Kind::Arr && !field.empty() &&
                 field.find_first_not_of("0123456789") == std::string::npos) {
          // A numeric field of any length is safe: overflow just misses (K1).
          size_t idx = 0;
          bool overflow = false;
          for (char ch : field) {
            size_t d = static_cast<size_t>(ch - '0');
            if (idx > (std::numeric_limits<size_t>::max() - d) / 10) { overflow = true; break; }
            idx = idx * 10 + d;
            if (idx >= el.arr->size() && el.arr->size() > 0) { /* keep scanning for overflow only */ }
          }
          if (!overflow && idx < el.arr->size()) f = &(*el.arr)[idx];
        }
        out.arr->push_back(f ? *f : Value::null());
      }
      return out;
    }
    if (base.kind == Kind::Obj) {
      const Value* f = base.get(field);
      return f ? *f : Value::null();
    }
    return Value::null();
  }

  Value index(const Value& base, const Value& idx) {
    if (base.kind == Kind::Arr) {
      if (idx.kind == Kind::Null) return Value::null();
      double d = toNumber(idx);
      if (d < 0 || d != std::floor(d) || d >= static_cast<double>(base.arr->size())) return Value::null();
      return (*base.arr)[static_cast<size_t>(d)];
    }
    if (base.kind == Kind::Obj) {
      if (idx.kind == Kind::Null) return Value::null();
      const Value* f = base.get(jsToString(idx));
      return f ? *f : Value::null();
    }
    return Value::null();
  }

  Value evalBinary(const Expr& e) {
    const std::string& op = e.s;
    if (op == "&&") {
      Value l = eval(*e.a, false);
      if (!truthy(l)) return l;
      return eval(*e.b2, false);
    }
    if (op == "||") {
      Value l = eval(*e.a, false);
      if (truthy(l)) return l;
      return eval(*e.b2, false);
    }
    Value l = eval(*e.a, false), r = eval(*e.b2, false);
    if (op == "+") {
      if (l.kind == Kind::Str || r.kind == Kind::Str) return Value::str(strOrEmpty(l) + strOrEmpty(r));
      return Value::number(toNumber(l) + toNumber(r));
    }
    if (op == "-") return Value::number(toNumber(l) - toNumber(r));
    if (op == "*") return Value::number(toNumber(l) * toNumber(r));
    if (op == "/") {
      double d = toNumber(r);
      return Value::number(d == 0 ? 0 : toNumber(l) / d);
    }
    if (op == "%") {
      double d = toNumber(r);
      return Value::number(d == 0 ? 0 : std::fmod(toNumber(l), d));
    }
    if (op == "==") return Value::boolean(looseEquals(l, r));
    if (op == "!=") return Value::boolean(!looseEquals(l, r));
    double x = toNumber(l), y = toNumber(r);
    if (op == ">") return Value::boolean(x > y);
    if (op == "<") return Value::boolean(x < y);
    if (op == ">=") return Value::boolean(x >= y);
    if (op == "<=") return Value::boolean(x <= y);
    return Value::null();
  }

  // ───────── schema checks ─────────

  bool isActionDef(const std::string& name) const {
    if (name == "ActionExpression") return true;
    if (lib.actions.count(name)) return true;
    if (!lib.defs.contains(name)) return false;
    const json& d = lib.defs[name];
    return d.is_object() && d.contains("properties") && d["properties"].contains("type") &&
           d["properties"]["type"].contains("const");
  }

  static std::string refName(const json& schema) {
    std::string r = schema["$ref"].get<std::string>();
    size_t p = r.rfind('/');
    return p == std::string::npos ? r : r.substr(p + 1);
  }

  bool isComponentSlot(const json& schema) const {
    if (schema.contains("$ref")) return lib.components.count(refName(schema)) > 0;
    if (schema.contains("anyOf") && !schema["anyOf"].empty()) {
      for (const auto& b : schema["anyOf"])
        if (!isComponentSlot(b)) return false;
      return true;
    }
    return false;
  }

  bool matches(const Value& v, const json& schema) const {
    if (!schema.is_object()) return true;
    if (schema.contains("$ref")) {
      std::string name = refName(schema);
      if (lib.components.count(name)) return v.kind == Kind::Comp;
      if (isActionDef(name)) {
        if (v.kind == Kind::Action) return true;
        if (v.kind == Kind::Arr) {
          for (const auto& el : *v.arr)
            if (el.kind != Kind::Action) return false;
          return true;
        }
        return false;
      }
      return lib.defs.contains(name) ? matches(v, lib.defs[name]) : true;
    }
    if (schema.contains("anyOf")) {
      for (const auto& b : schema["anyOf"])
        if (matches(v, b)) return true;
      return false;
    }
    if (schema.contains("const")) {
      const json& c = schema["const"];
      return c.is_string() && v.kind == Kind::Str && v.s == c.get<std::string>();
    }
    if (schema.contains("enum")) {
      if (v.kind != Kind::Str) return false;
      for (const auto& x : schema["enum"])
        if (x.is_string() && x.get<std::string>() == v.s) return true;
      return false;
    }
    if (schema.contains("type") && schema["type"].is_string()) {
      const std::string t = schema["type"].get<std::string>();
      if (t == "string") return v.kind == Kind::Str;
      if (t == "number") return v.kind == Kind::Num;
      if (t == "integer") return v.kind == Kind::Num && v.n == std::floor(v.n);
      if (t == "boolean") return v.kind == Kind::Bool;
      if (t == "object") return v.kind == Kind::Obj;
      if (t == "array") {
        if (v.kind != Kind::Arr) return false;
        if (schema.contains("items"))
          for (const auto& el : *v.arr)
            if (el.kind != Kind::Null && !matches(el, schema["items"])) return false;
        return true;
      }
      if (t == "null") return v.kind == Kind::Null;
    }
    return true;
  }

  // Validates one prop value. Arrays lose invalid items (reported); returns false when the value
  // itself does not fit. Errors are recorded by the caller for the value itself.
  bool validateProp(Value& v, const json& schema, const Expr* node, const std::string& comp, const std::string& path) {
    json s = schema;
    if (s.contains("$ref") && !lib.components.count(refName(s)) && !isActionDef(refName(s)) &&
        lib.defs.contains(refName(s)))
      s = lib.defs[refName(s)];
    if (s.contains("type") && s["type"] == "array") {
      if (v.kind != Kind::Arr) return false;
      if (s.contains("items")) {
        std::vector<Value> kept;
        size_t idx = 0;
        for (auto& el : *v.arr) {
          ++idx;
          if (el.kind == Kind::Null || matches(el, s["items"]) || streaming) kept.push_back(el);
          else err("type-mismatch", node, comp, path, idx);
        }
        *v.arr = std::move(kept);
      }
      return true;
    }
    return matches(v, s);
  }

  // ───────── component calls ─────────

  Value evalCall(const Expr& e, bool /*valuePos*/) {
    auto cit = lib.components.find(e.s);
    if (cit == lib.components.end()) {
      err("unknown-component", &e, e.s);
      return omitted();
    }
    if (defaultsMode) return Value::null();
    const ComponentSpec& cs = cit->second;
    if (e.args.size() > cs.props.size()) err("excess-args", &e, cs.name);
    Value out;
    out.kind = Kind::Comp;
    out.s = cs.name;
    out.site = site;
    out.obj = std::make_shared<std::vector<std::pair<std::string, Value>>>();
    bool drop = false;
    for (size_t i = 0; i < cs.props.size(); ++i) {
      const PropSpec& p = cs.props[i];
      std::string path = "/" + p.name;
      auto defaultOf = [&]() -> const json* {
        return p.schema.contains("default") ? &p.schema["default"] : nullptr;
      };
      if (i >= e.args.size()) {
        // Recovery by the schema default (L8.4): the default is written, not just kept.
        // A required prop with a default is satisfied by that default: no missing-required.
        if (p.required) {
          if (defaultOf()) out.obj->emplace_back(p.name, fromJson(*defaultOf()));
          else {
            err("missing-required", &e, cs.name, path);
            drop = true;
          }
        } else if (defaultOf()) {
          out.obj->emplace_back(p.name, fromJson(*defaultOf()));
        }
        continue;
      }
      SitePart part(site, "/" + std::to_string(i));
      Value v = eval(*e.args[i], true);
      bool unres = v.unresolved || (e.args[i]->k == EK::Ref && v.unresolved);
      // A $variable binds whatever it holds, null included (section 5.2).
      const bool binds = p.bindable && e.args[i]->k == EK::State && !v.omit;
      if (!binds && (v.kind == Kind::Null || v.omit)) {
        if (p.required) {
          bool silent = streaming && unres;
          if (!silent) err("null-required", &e, cs.name, path);
          if (defaultOf()) out.obj->emplace_back(p.name, fromJson(*defaultOf()));
          else drop = true;
        }
        continue;
      }
      v.unresolved = false;
      if (binds) {
        Value b;
        b.kind = Kind::Binding;
        b.s = e.args[i]->s;
        out.obj->emplace_back(p.name, std::move(b));
        continue;
      }
      if (validateProp(v, p.schema, &e, cs.name, path)) {
        out.obj->emplace_back(p.name, std::move(v));
      } else if (streaming) {
        out.obj->emplace_back(p.name, std::move(v));  // deferred: keep the value until the stream ends
      } else {
        err("type-mismatch", &e, cs.name, path);
        if (defaultOf()) out.obj->emplace_back(p.name, fromJson(*defaultOf()));
        else if (p.required) drop = true;
      }
    }
    if (drop) return omitted();
    return out;
  }

  // ───────── functions and actions ─────────

  static Value roundList(const Value& v, const std::function<double(double)>& f) {
    if (v.kind == Kind::Arr) {
      Value out = Value::array();
      for (const auto& el : *v.arr) out.arr->push_back(roundList(el, f));
      return out;
    }
    return Value::number(f(toNumber(v)));
  }

  Value evalFunc(const Expr& e) {
    const std::string& name = e.s;
    auto arg = [&](size_t i) -> Value { return i < e.args.size() ? eval(*e.args[i], false) : Value::null(); };

    // Built-ins.
    if (name == "Count") { Value a = arg(0); return Value::number(a.kind == Kind::Arr ? static_cast<double>(a.arr->size()) : 0); }
    if (name == "First" || name == "Last") {
      Value a = arg(0);
      if (a.kind != Kind::Arr || a.arr->empty()) return Value::null();
      return name == "First" ? a.arr->front() : a.arr->back();
    }
    if (name == "Sum" || name == "Avg" || name == "Min" || name == "Max") {
      Value a = arg(0);
      if (a.kind != Kind::Arr || a.arr->empty()) return Value::number(0);
      double acc = name == "Min" ? INFINITY : name == "Max" ? -INFINITY : 0;
      for (const auto& el : *a.arr) {
        double d = toNumber(el);
        if (name == "Min") acc = std::min(acc, d);
        else if (name == "Max") acc = std::max(acc, d);
        else acc += d;
      }
      if (name == "Avg") acc /= static_cast<double>(a.arr->size());
      return Value::number(acc);
    }
    if (name == "Filter") {
      Value a = arg(0);
      if (a.kind != Kind::Arr) return Value::array();
      std::string field = strOrEmpty(arg(1)), op = e.args.size() > 2 ? strOrEmpty(arg(2)) : "==";
      if (op.empty()) op = "==";
      Value target = arg(3);
      Value out = Value::array();
      for (const auto& el : *a.arr) {
        Value tmp;
        const Value* fv = field.empty() ? &el : pathGet(el, field, tmp);
        bool keep = false;
        if (op == "==") keep = looseEquals(*fv, target);
        else if (op == "!=") keep = !looseEquals(*fv, target);
        else if (op == ">") keep = toNumber(*fv) > toNumber(target);
        else if (op == "<") keep = toNumber(*fv) < toNumber(target);
        else if (op == ">=") keep = toNumber(*fv) >= toNumber(target);
        else if (op == "<=") keep = toNumber(*fv) <= toNumber(target);
        else if (op == "contains") keep = strOrEmpty(*fv).find(strOrEmpty(target)) != std::string::npos;
        if (keep) out.arr->push_back(el);
      }
      return out;
    }
    if (name == "Sort") {
      Value a = arg(0);
      if (a.kind != Kind::Arr) return a;
      std::string field = strOrEmpty(arg(1));
      bool desc = e.args.size() > 2 && arg(2).kind == Kind::Str && arg(2).s == "desc";
      std::vector<Value> items = *a.arr;
      auto keyOf = [&](const Value& el) {
        Value tmp;
        const Value* fv = field.empty() ? &el : pathGet(el, field, tmp);
        return *fv;
      };
      auto numeric = [](const Value& v, double& d) {
        if (v.kind == Kind::Num) { d = v.n; return true; }
        if (v.kind == Kind::Str) {
          double x = jsStringToNumber(v.s);
          bool blank = isJsBlank(v.s);
          if (!std::isnan(x) && !blank) { d = x; return true; }
        }
        return false;
      };
      std::stable_sort(items.begin(), items.end(), [&](const Value& l, const Value& r) {
        Value kl = keyOf(l), kr = keyOf(r);
        double dl, dr;
        int c;
        if (numeric(kl, dl) && numeric(kr, dr)) c = dl < dr ? -1 : dl > dr ? 1 : 0;
        else c = localeCompare(strOrEmpty(kl), strOrEmpty(kr));
        return desc ? c > 0 : c < 0;
      });
      Value out = Value::array();
      *out.arr = std::move(items);
      return out;
    }
    if (name == "Round") {
      Value a = arg(0);
      double dec = e.args.size() > 1 ? toNumber(arg(1)) : 0;
      double f = std::pow(10.0, dec);
      return roundList(a, [f](double x) { return std::floor(x * f + 0.5) / f; });
    }
    if (name == "Abs") return roundList(arg(0), [](double x) { return std::fabs(x); });
    if (name == "Floor") return roundList(arg(0), [](double x) { return std::floor(x); });
    if (name == "Ceil") return roundList(arg(0), [](double x) { return std::ceil(x); });
    if (name == "Each") {
      Value a = arg(0);
      Value out = Value::array();
      if (a.kind != Kind::Arr || e.args.size() < 3) return out;
      std::string var = strOrEmpty(arg(1));
      size_t at = 0;
      for (const auto& el : *a.arr) {
        loops.emplace_back(var, el);
        SitePart part(site, "#" + std::to_string(at++));
        Value v = eval(*e.args[2], true);
        loops.pop_back();
        if (v.omit || (e.args[2]->k == EK::Ref && v.unresolved)) continue;
        out.arr->push_back(std::move(v));
      }
      return out;
    }

    // Built-in actions.
    auto oneAction = [&](ActionStep st) {
      Value v;
      v.kind = Kind::Action;
      v.steps = std::make_shared<std::vector<ActionStep>>();
      st.source = sourceOf(e, 0, 1);
      v.steps->push_back(std::move(st));
      return v;
    };
    if (name == "Set" || name == "Reset" || name == "Run" || name == "ToAssistant" || name == "OpenUrl") {
      if (defaultsMode) return Value::null();
      ActionStep st;
      st.name = name;
      if (name == "Set") {
        if (!e.args.empty()) st.args.push_back(Value::str(targetName(*e.args[0])));
        st.args.push_back(arg(1));
      } else if (name == "Reset" || name == "Run") {
        for (const auto& a : e.args) st.args.push_back(Value::str(targetName(*a)));
      } else {
        for (size_t i = 0; i < e.args.size(); ++i) st.args.push_back(arg(i));
      }
      return oneAction(std::move(st));
    }

    // Custom actions and functions.
    auto ait = lib.actions.find(name);
    if (ait != lib.actions.end()) {
      if (defaultsMode) return Value::null();
      std::vector<Value> args;
      if (!checkArgs(e, ait->second, args, /*action=*/true)) return Value::null();
      ActionStep st;
      st.name = name;
      st.args = std::move(args);
      return oneAction(std::move(st));
    }
    auto fit = lib.functions.find(name);
    if (fit != lib.functions.end()) {
      if (defaultsMode) return Value::null();
      std::vector<Value> args;
      if (!checkArgs(e, fit->second, args, /*action=*/false)) return Value::null();
      auto impl = lib.impls.find(name);
      if (impl == lib.impls.end()) return Value::null();
      Value r;
      try {
        r = impl->second(args);
      } catch (...) {  // a throwing host function becomes runtime-error, never a crash (K4)
        err("runtime-error", &e);
        return Value::null();
      }
      if (!fit->second.returns.empty() && r.kind != Kind::Null && !matches(r, fit->second.returns)) {
        err("runtime-error", &e);
        return Value::null();
      }
      return r;
    }
    err("unknown-function", &e);
    return Value::null();
  }

  std::shared_ptr<const ActionSource> sourceOf(const Expr& e, size_t index, size_t count) const {
    std::shared_ptr<const Expr> expr = e.weak_from_this().lock();
    if (!expr) return nullptr;
    return std::make_shared<ActionSource>(ActionSource{std::move(expr), loops, index, count});
  }

  static std::string targetName(const Expr& e) {
    if (e.k == EK::State || e.k == EK::Ref) return e.s;
    return "";
  }

  // Argument checks shared by custom functions and actions (language.md 3.6, 6.3).
  bool checkArgs(const Expr& e, const FuncSpec& f, std::vector<Value>& out, bool action) {
    if (e.args.size() > f.params.size()) err("excess-args", &e, f.name);
    bool fail = false;
    for (size_t i = 0; i < f.params.size(); ++i) {
      const PropSpec& p = f.params[i];
      std::string path = "/" + p.name;
      bool hasDefault = p.schema.contains("default");
      if (i >= e.args.size()) {
        if (p.required && !hasDefault && !streaming) {
          err("missing-required", &e, f.name, path);
          fail = true;
        }
        // A missing argument takes the parameter default (L3.13).
        out.push_back(hasDefault ? fromJson(p.schema["default"]) : Value::null());
        continue;
      }
      const Expr& ae = *e.args[i];
      Value v = eval(ae, false);
      if (v.kind == Kind::Null) {
        if (p.required && !hasDefault) {
          if (isLiteralExpr(ae)) err("null-required", &e, f.name, path);
          if (!streaming) fail = true;  // a runtime null (unset variable, unresolved reference) is silent
        }
        out.push_back(hasDefault && p.required ? fromJson(p.schema["default"]) : Value::null());
        continue;
      }
      v.unresolved = false;
      if (!matches(v, p.schema)) {
        if (streaming) {  // deferred while streaming (L3.15)
          out.push_back(std::move(v));
          continue;
        }
        err(isLiteralExpr(ae) ? "type-mismatch" : "runtime-error", &e, f.name, path);
        if (action || (p.required && !hasDefault)) fail = true;
        out.push_back(hasDefault ? fromJson(p.schema["default"]) : Value::null());
        continue;
      }
      out.push_back(std::move(v));
    }
    return !fail;
  }

  Value evalActionList(const Expr& e) {
    if (defaultsMode) return Value::null();
    Value out;
    out.kind = Kind::Action;
    out.steps = std::make_shared<std::vector<ActionStep>>();
    if (!e.args.empty()) {
      Value list = eval(*e.args[0], false);
      auto absorb = [&](const Value& v) {
        if (v.kind == Kind::Action)
          for (const auto& st : *v.steps) out.steps->push_back(st);
      };
      if (list.kind == Kind::Arr)
        for (const auto& el : *list.arr) absorb(el);
      else absorb(list);
    }
    // The steps are read again from the whole list, so that a conditional element can change.
    for (size_t i = 0; i < out.steps->size(); ++i) (*out.steps)[i].source = sourceOf(e, i, out.steps->size());
    return out;
  }
};

// Reference scan for unresolved names and reachability.
void collectRefs(const Expr& e, std::set<std::string>& shadow, std::vector<std::string>& out) {
  switch (e.k) {
    case EK::Ref:
      if (!shadow.count(e.s)) out.push_back(e.s);
      return;
    case EK::Array: case EK::Call: case EK::Query: case EK::Mutation: case EK::ActionList:
      for (const auto& a : e.args) collectRefs(*a, shadow, out);
      return;
    case EK::Func: {
      if (e.s == "Each" && e.args.size() >= 3) {
        collectRefs(*e.args[0], shadow, out);
        std::string var = e.args[1]->k == EK::Str ? e.args[1]->s : "";
        bool added = !var.empty() && shadow.insert(var).second;
        collectRefs(*e.args[2], shadow, out);
        if (added) shadow.erase(var);
        return;
      }
      for (const auto& a : e.args) collectRefs(*a, shadow, out);
      return;
    }
    case EK::Object:
      for (const auto& kv : e.entries) collectRefs(*kv.second, shadow, out);
      return;
    case EK::Unary: collectRefs(*e.a, shadow, out); return;
    case EK::Binary: collectRefs(*e.a, shadow, out); collectRefs(*e.b2, shadow, out); return;
    case EK::Ternary: collectRefs(*e.a, shadow, out); collectRefs(*e.b2, shadow, out); collectRefs(*e.c, shadow, out); return;
    case EK::Member: collectRefs(*e.a, shadow, out); return;
    case EK::Index: collectRefs(*e.a, shadow, out); collectRefs(*e.b2, shadow, out); return;
    case EK::Assign: collectRefs(*e.b2, shadow, out); return;
    default: return;
  }
}

}  // namespace

// ═════════════════════════ Stream facade ═════════════════════════

struct Stream::Impl {
  const Library& lib;
  std::string raw;
  std::map<std::string, Value> store;
  std::set<std::string> userSet;
  std::map<std::string, Value> resolved;  // query results and mutation states given by the host
  std::map<std::string, Value> frozenDefaults;  // state defaults computed once, at the first final build (L5.2)
  bool ended = false;                           // a feed after end() opens a new stream (L4.8)
  explicit Impl(const Library& l) : lib(l) {}

  Result build(bool finalize) {
    try {
      Result r = buildInner(finalize);
      if (finalize) ended = true;
      return r;
    } catch (...) {  // any internal exception becomes parse-exception, never an abort (L8.10)
      if (finalize) ended = true;
      Result res;
      Error e;
      e.code = "parse-exception";
      res.errors.push_back(std::move(e));
      return res;
    }
  }

  bool again(ActionStep& step, const std::map<std::string, Value>& overrides) {
    if (!step.source) return false;
    try {
      ActionStep out = step;
      bool ok = false;
      buildInner(ended, &out, &overrides, &ok);
      if (ok) step = std::move(out);
      return ok;
    } catch (...) {
      return false;
    }
  }

  // Stream::reevaluate, run while the evaluator of a build is alive. `state` is that build's store.
  static bool evaluateStep(Eval& ev, std::map<std::string, Value>& state, ActionStep& step,
                           const std::map<std::string, Value>& overrides) {
    const ActionSource& src = *step.source;
    std::vector<std::string> refs;
    std::set<std::string> shadow;
    for (const auto& kv : src.loops) shadow.insert(kv.first);
    collectRefs(*src.expr, shadow, refs);
    for (const auto& r : refs)
      if (!ev.byName.count(r)) return false;
    for (const auto& kv : overrides) state[kv.first] = kv.second;
    ev.loops = src.loops;
    ev.resolving.clear();
    ev.cur.clear();
    ev.site.clear();
    ev.errors.clear();
    ev.errKeys.clear();
    ev.evalNodes = 0;
    ev.budgetExceeded = false;
    Value v = ev.eval(*src.expr, false);
    if (v.kind != Kind::Action || !v.steps || v.steps->size() != src.count) return false;
    step = (*v.steps)[src.index];
    return true;
  }

  Result buildInner(bool finalize, ActionStep* step = nullptr, const std::map<std::string, Value>* overrides = nullptr,
                    bool* stepOk = nullptr) {
    Result res;
    std::map<std::string, Value> local;  // rebuilt each time: partial snapshots never leak state
    for (const auto& n : userSet) { auto f = store.find(n); if (f != store.end()) local[n] = f->second; }
    std::string prepared = prepareSource(raw);
    bool incomplete = false;
    std::vector<Stmt> stmts = parseProgram(prepared, finalize, &incomplete);
    res.incomplete = finalize ? incomplete : false;
    if (finalize) res.incomplete = incomplete;

    Eval ev(lib, stmts, local);
    ev.streaming = !finalize;
    ev.resolved = &resolved;

    // Winners: the later statement wins whatever the kind (2.4).
    std::vector<size_t> winners;
    for (size_t i = 0; i < stmts.size(); ++i)
      if (ev.byName[stmts[i].id] == i) winners.push_back(i);
    for (size_t i : winners) res.statements.push_back(stmts[i].id);

    // State defaults, in order (5.1).
    for (size_t i : winners)
      if (stmts[i].kind == SK::State) ev.uninitialized.insert(stmts[i].id);
    ev.defaultsMode = true;
    for (size_t i : winners) {
      if (stmts[i].kind != SK::State) continue;
      const std::string& name = stmts[i].id;
      ev.cur = name;
      // A default is computed once (L5.2): after the first final build its
      // frozen value is reused, so it no longer follows later state changes.
      auto frozen = frozenDefaults.find(name);
      Value def;
      if (finalize && frozen != frozenDefaults.end()) {
        def = frozen->second;
      } else {
        def = ev.eval(*stmts[i].expr, false);
        if (finalize) frozenDefaults[name] = def;
      }
      res.defaults.emplace_back(name, def);
      if (!userSet.count(name)) local[name] = std::move(def);
      else if (!local.count(name)) local[name] = Value::null();
      ev.uninitialized.erase(name);
    }
    ev.defaultsMode = false;
    ev.errors.clear();
    ev.errKeys.clear();

    // Entry (2.2).
    std::string entry;
    bool fallback = false;
    auto rit = ev.byName.find("root");
    if (rit != ev.byName.end() && stmts[rit->second].kind != SK::State) {
      entry = "root";
    } else {
      for (size_t i : winners) {
        const Stmt& s = stmts[i];
        if (s.kind == SK::Value && s.expr->k == EK::Call && s.expr->s == lib.root) {
          entry = s.id;
          fallback = true;
          break;
        }
      }
    }
    if (!entry.empty()) {
      ev.cur = entry;
      Value v = ev.evalRef(entry);
      v.unresolved = false;
      if (v.kind == Kind::Comp && !v.omit) {
        res.root = std::move(v);
        res.hasRoot = true;
        if (fallback && finalize) { Error e; e.code = "no-root"; e.warning = true; ev.errors.push_back(e); }
      } else {
        if (finalize && !v.omit) { Error e; e.code = "no-root"; ev.errors.push_back(e); }
        else if (finalize && v.omit) { /* dropped root component already reported */ }
      }
    } else if (finalize) {
      Error e;
      // Non-empty text that yields no statement at all is parse-failed (L8.9), not no-root.
      e.code = stmts.empty() && !prepared.empty() ? "parse-failed" : "no-root";
      ev.errors.push_back(e);
    }

    // Diagnostic pass over every other value statement: errors and unresolved names (8.1).
    ev.diag = true;
    for (size_t i : winners) {
      if (stmts[i].kind != SK::Value) continue;
      ev.resolving.clear();
      ev.cur = stmts[i].id;
      ev.evalRef(stmts[i].id);
    }
    ev.diag = false;

    // Unresolved names: static scan of every winner statement.
    for (size_t i : winners) {
      std::vector<std::string> refs;
      std::set<std::string> shadow;
      collectRefs(*stmts[i].expr, shadow, refs);
      for (const auto& r : refs)
        if (!ev.byName.count(r)) ev.addUnresolved(r);
    }

    // Orphans (2.3): value statements the entry cannot reach.
    if (!entry.empty()) {
      std::set<std::string> reach;
      std::vector<std::string> work;
      auto visit = [&](const std::string& n) { if (reach.insert(n).second) work.push_back(n); };
      visit(entry);
      for (size_t i : winners)
        if (stmts[i].kind != SK::Value) visit(stmts[i].id);
      while (!work.empty()) {
        std::string n = work.back();
        work.pop_back();
        auto f = ev.byName.find(n);
        if (f == ev.byName.end()) continue;
        std::vector<std::string> refs;
        std::set<std::string> shadow;
        collectRefs(*stmts[f->second].expr, shadow, refs);
        for (const auto& r : refs) visit(r);
      }
      for (size_t i : winners)
        if (stmts[i].kind == SK::Value && !reach.count(stmts[i].id)) res.orphans.push_back(stmts[i].id);
    }

    // Query and mutation statements with their arguments as the current state reads (6.1, 6.2).
    // Evaluating them reports nothing new: the error list stays what the program itself produced.
    {
      size_t keep = ev.errors.size();
      for (size_t i : winners) {
        if (stmts[i].kind != SK::Query && stmts[i].kind != SK::Mutation) continue;
        const Expr& q = *stmts[i].expr;
        ToolCallSpec spec;
        spec.id = stmts[i].id;
        ev.cur = spec.id;
        if (!q.args.empty()) {
          Value tool = ev.eval(*q.args[0], false);
          if (tool.kind == Kind::Str) spec.tool = tool.s;
        }
        if (q.args.size() > 1) spec.args = ev.eval(*q.args[1], false);
        if (stmts[i].kind == SK::Query && q.args.size() > 3) {
          Value refresh = ev.eval(*q.args[3], false);
          if (refresh.kind == Kind::Num) spec.refreshSeconds = refresh.n;
        }
        (stmts[i].kind == SK::Query ? res.queries : res.mutations).push_back(std::move(spec));
      }
      ev.errors.resize(keep);
    }

    res.errors = std::move(ev.errors);
    res.unresolved = ev.unresolvedList;
    for (const auto& kv : local) res.state.emplace_back(kv.first, kv.second);
    if (step) *stepOk = evaluateStep(ev, local, *step, *overrides);
    return res;
  }
};

Stream::Stream(const Library& lib) : impl_(std::make_unique<Impl>(lib)) {}
Stream::~Stream() = default;
void Stream::feed(std::string_view chunk) {
  if (impl_->ended) {  // chunks after the end open a new stream (L4.8)
    impl_->raw.clear();
    impl_->store.clear();
    impl_->userSet.clear();
    impl_->resolved.clear();
    impl_->frozenDefaults.clear();
    impl_->ended = false;
  }
  impl_->raw.append(chunk);
}
Result Stream::snapshot() { return impl_->build(false); }
Result Stream::end() { return impl_->build(true); }
void Stream::reset() {
  impl_->raw.clear();
  impl_->store.clear();
  impl_->userSet.clear();
  impl_->resolved.clear();
  impl_->frozenDefaults.clear();
  impl_->ended = false;
}
void Stream::clearState(const std::string& name) {
  impl_->store.erase(name);
  impl_->userSet.erase(name);
}
void Stream::setResolved(const std::string& name, Value v) { impl_->resolved[name] = std::move(v); }
bool Stream::reevaluate(ActionStep& step, const std::map<std::string, Value>& overrides) {
  return impl_->again(step, overrides);
}
void Stream::setState(const std::string& name, Value v) {
  impl_->store[name] = std::move(v);
  impl_->userSet.insert(name);
}

Result parse(const Library& lib, std::string_view text) {
  Stream s(lib);
  s.feed(text);
  return s.end();
}

// ═════════════════════════ Serialization (9.2) ═════════════════════════

namespace {

bool isPlainIdent(const std::string& s) {
  if (s.empty()) return false;
  auto start = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
  if (!start(s[0])) return false;
  for (char c : s)
    if (!start(c) && !(c >= '0' && c <= '9')) return false;
  return true;
}

std::string quoteText(const std::string& s) {
  return json(sanitizeUtf8(s)).dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string serializeValue(const Library& lib, const Value& v, int depth);

std::string serializeStep(const Library& lib, const ActionStep& st, int depth) {
  std::string out = "@" + st.name + "(";
  for (size_t i = 0; i < st.args.size(); ++i) {
    if (i) out += ", ";
    bool target = (st.name == "Set" && i == 0) || st.name == "Reset" || st.name == "Run";
    if (target && st.args[i].kind == Kind::Str && (isPlainIdent(st.args[i].s) || (!st.args[i].s.empty() && st.args[i].s[0] == '$')))
      out += st.args[i].s;
    else
      out += serializeValue(lib, st.args[i], depth + 1);
  }
  out += ')';
  return out;
}

std::string serializeValue(const Library& lib, const Value& v, int depth) {
  if (depth > static_cast<int>(kMaxParseDepth)) return "null";
  switch (v.kind) {
    case Kind::Null: return "null";
    case Kind::Bool: return v.b ? "true" : "false";
    case Kind::Num: return std::isfinite(v.n) ? jsNumberToString(v.n) : "null";
    case Kind::Str: return quoteText(v.s);
    case Kind::Binding: return v.s.empty() || v.s[0] == '$' ? v.s : "$" + v.s;
    case Kind::Arr: {
      std::string out = "[";
      bool first = true;
      for (const auto& e : *v.arr) {
        if (!first) out += ", ";
        first = false;
        out += serializeValue(lib, e, depth + 1);
      }
      return out + ']';
    }
    case Kind::Obj: {
      std::string out = "{";
      bool first = true;
      for (const auto& kv : *v.obj) {
        if (!first) out += ", ";
        first = false;
        out += isPlainIdent(kv.first) ? kv.first : quoteText(kv.first);
        out += ": ";
        out += serializeValue(lib, kv.second, depth + 1);
      }
      return out + '}';
    }
    case Kind::Comp: {
      auto it = lib.components.find(v.s);
      std::string out = v.s + "(";
      if (it == lib.components.end()) {
        bool first = true;
        for (const auto& kv : *v.obj) {
          if (!first) out += ", ";
          first = false;
          out += serializeValue(lib, kv.second, depth + 1);
        }
        return out + ')';
      }
      const ComponentSpec& cs = it->second;
      int last = -1;
      for (size_t i = 0; i < cs.props.size(); ++i) {
        const Value* p = v.get(cs.props[i].name);
        if (p && p->kind != Kind::Null) last = static_cast<int>(i);
      }
      for (int i = 0; i <= last; ++i) {
        if (i) out += ", ";
        const Value* p = v.get(cs.props[static_cast<size_t>(i)].name);
        out += p ? serializeValue(lib, *p, depth + 1) : "null";
      }
      return out + ')';
    }
    case Kind::Action: {
      if (!v.steps || v.steps->empty()) return "Action([])";
      if (v.steps->size() == 1) return serializeStep(lib, v.steps->front(), depth + 1);
      std::string out = "Action([";
      bool first = true;
      for (const auto& st : *v.steps) {
        if (!first) out += ", ";
        first = false;
        out += serializeStep(lib, st, depth + 1);
      }
      return out + "])";
    }
  }
  return "null";
}

}  // namespace

std::string serialize(const Library& lib, const Value& v) { return serializeValue(lib, v, 0); }

// ═════════════════════════ Canonical JSON ═════════════════════════

static json numJson(double d) {
  if (std::isnan(d)) return nullptr;
  if (d == std::floor(d) && std::fabs(d) < 9e15) return static_cast<long long>(d);
  return d;
}

json toJson(const Value& v) {
  switch (v.kind) {
    case Kind::Null: return nullptr;
    case Kind::Bool: return v.b;
    case Kind::Num: return numJson(v.n);
    case Kind::Str: return sanitizeUtf8(v.s);  // lone surrogates and invalid bytes are already U+FFFD-safe
    case Kind::Arr: {
      json a = json::array();
      for (const auto& e : *v.arr) a.push_back(toJson(e));
      return a;
    }
    case Kind::Obj: {
      json o = json::object();
      for (const auto& kv : *v.obj) o[kv.first] = toJson(kv.second);
      return o;
    }
    case Kind::Comp: {
      json props = json::object();
      for (const auto& kv : *v.obj)
        if (kv.second.kind != Kind::Null) props[kv.first] = toJson(kv.second);
      return json{{"type", v.s}, {"props", props}};
    }
    case Kind::Action: {
      json acts = json::array();
      for (const auto& st : *v.steps) {
        json args = json::array();
        for (const auto& a : st.args) args.push_back(toJson(a));
        acts.push_back(json{{"action", st.name}, {"args", args}});
      }
      return json{{"actions", acts}};
    }
    case Kind::Binding: return json{{"$binding", v.s}};
  }
  return nullptr;
}

json toCanonical(const Result& r, bool withErrorObjects) {
  json out = json::object();
  out["root"] = r.hasRoot ? toJson(r.root) : json(nullptr);
  json errs = json::array();
  json objs = json::array();
  for (const auto& e : r.errors) {
    json x = json{{"code", e.code}};
    if (!e.statementId.empty()) x["statementId"] = e.statementId;
    errs.push_back(x);
    json o = json{{"source", "parser"}, {"code", e.code}};
    if (!e.statementId.empty()) o["statementId"] = e.statementId;
    if (!e.component.empty()) o["component"] = e.component;
    if (!e.path.empty()) o["path"] = e.path;
    objs.push_back(o);
  }
  out["errors"] = errs;
  out["unresolved"] = r.unresolved;
  out["orphans"] = r.orphans;
  out["incomplete"] = r.incomplete;
  json st = json::object();
  for (const auto& kv : r.state) st[kv.first] = toJson(kv.second);
  out["state"] = st;
  json stmts = json::array();
  for (const auto& s : r.statements) stmts.push_back(s);
  out["statements"] = stmts;
  if (withErrorObjects) out["errorObjects"] = objs;
  return out;
}

// ═════════════════════════ JSON values ═════════════════════════

Value fromJson(const json& j) {
  if (j.is_null()) return Value::null();
  if (j.is_boolean()) return Value::boolean(j.get<bool>());
  if (j.is_number()) return Value::number(j.get<double>());
  if (j.is_string()) return Value::str(sanitizeUtf8(j.get<std::string>()));
  if (j.is_array()) {
    Value a = Value::array();
    for (const auto& e : j) a.arr->push_back(fromJson(e));
    return a;
  }
  Value o = Value::object();
  for (auto it = j.begin(); it != j.end(); ++it) o.set(it.key(), fromJson(it.value()));
  return o;
}

// ═════════════════════════ Incremental editing (7) ═════════════════════════

namespace {

struct SrcStmt {
  std::string id;
  std::string text;          // the statement as written, from its name to its last token
  std::vector<Token> tokens;  // tokens of the right side
};

// Reads a text with sections 1.2 and 1.4 (fences, comments, multi-line ternaries) and cuts it into statements.
std::vector<SrcStmt> splitSource(std::string_view raw) {
  std::string prepared = prepareSource(raw);
  LexResult lex = tokenize(prepared);
  std::vector<SrcStmt> out;
  for (RawStmt& r : splitStatements(lex.tokens)) {
    if (r.tokens.empty()) continue;
    SrcStmt s;
    s.id = r.id;
    s.text = prepared.substr(r.start, r.tokens.back().end - r.start);
    s.tokens = std::move(r.tokens);
    out.push_back(std::move(s));
  }
  return out;
}

}  // namespace

std::string mergePatch(std::string_view current, std::string_view patch) {
  std::vector<SrcStmt> merged;
  auto find = [&](const std::string& id) {
    for (size_t i = 0; i < merged.size(); ++i)
      if (merged[i].id == id) return static_cast<int>(i);
    return -1;
  };
  // Each name once: a later definition replaces the earlier one in place.
  auto put = [&](SrcStmt s) {
    int at = find(s.id);
    if (at < 0) merged.push_back(std::move(s));
    else merged[static_cast<size_t>(at)] = std::move(s);
  };
  for (SrcStmt& s : splitSource(current)) put(std::move(s));
  for (SrcStmt& s : splitSource(patch)) {
    if (s.tokens.size() == 1 && s.tokens[0].t == T::Null) {  // `name = null` deletes
      int at = find(s.id);
      if (at >= 0) merged.erase(merged.begin() + at);
      continue;
    }
    put(std::move(s));
  }

  // Remove the value statements `root` cannot reach, unless there is no `root` statement.
  struct Parsed { SK kind; ExprP expr; };
  std::unordered_map<std::string, Parsed> parsed;
  for (const SrcStmt& s : merged) {
    bool ok = true;
    Parsed p;
    p.expr = parseExpression(s.tokens, &ok);
    p.kind = p.expr->k == EK::Query ? SK::Query : p.expr->k == EK::Mutation ? SK::Mutation
             : (!s.id.empty() && s.id[0] == '$') ? SK::State : SK::Value;
    parsed[s.id] = std::move(p);
  }
  auto rootIt = parsed.find("root");
  if (rootIt != parsed.end() && rootIt->second.kind != SK::State) {
    std::set<std::string> reach;
    std::vector<std::string> work;
    auto visit = [&](const std::string& n) { if (reach.insert(n).second) work.push_back(n); };
    visit("root");
    for (const SrcStmt& s : merged)
      if (parsed[s.id].kind != SK::Value) visit(s.id);  // state, query and mutation statements are always kept
    while (!work.empty()) {
      std::string n = work.back();
      work.pop_back();
      auto f = parsed.find(n);
      if (f == parsed.end()) continue;
      std::vector<std::string> refs;
      std::set<std::string> shadow;
      collectRefs(*f->second.expr, shadow, refs);
      for (const auto& r : refs) visit(r);
    }
    std::vector<SrcStmt> kept;
    for (SrcStmt& s : merged)
      if (reach.count(s.id)) kept.push_back(std::move(s));
    merged = std::move(kept);
  }

  std::string out;
  for (size_t i = 0; i < merged.size(); ++i) {
    if (i) out += '\n';
    out += merged[i].text;
  }
  return out;
}

// ═════════════════════════ Interaction session (5.2, 5.3, 6) ═════════════════════════

json HostEvent::toJson() const {
  json e = json::object();
  e["type"] = type;
  e["humanFriendlyMessage"] = humanFriendlyMessage;
  e["params"] = params;
  if (hasFormName) e["formName"] = formName;
  e["formState"] = formState;
  return e;
}

struct Session::Impl {
  const Library& lib;
  ToolFn tools;
  SessionRoles roles;
  Stream stream;
  Result cur;
  bool finished = false;
  std::map<std::string, std::string> lastQueryKey;  // query id -> tool + args of its latest fetch
  std::set<std::string> runningMutations;
  std::map<std::string, json> fieldsByForm;  // form name ("" = page level) -> typed fields: name -> { value, componentType }
  std::vector<HostEvent> events;
  std::vector<ToolCall> calls;
  std::vector<SessionError> errors;
  // Secrets seen so far (see the Session comment): they only accumulate.
  std::set<std::string> secretVars;                                // $variables that hold a password
  std::set<std::pair<std::string, std::string>> secretFields;      // (form name, field name)
  std::set<std::string> secretValues;                              // the passwords themselves

  Impl(const Library& l, ToolFn t, SessionRoles r) : lib(l), tools(std::move(t)), roles(std::move(r)), stream(l) {}

  void refresh() {
    cur = finished ? stream.end() : stream.snapshot();
    noteSecrets();
  }

  // ───────── secrets ─────────

  static const char* mask() { return "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"; }

  bool isSecretInput(const Value& c) const {
    const Value* t = isInput(c) ? c.get(roles.inputTypeProp) : nullptr;
    return t && t->kind == Kind::Str && t->s == roles.secretType;
  }

  void noteValue(const Value& v) {
    if (v.kind == Kind::Str && !v.s.empty()) secretValues.insert(v.s);
    else if (v.kind == Kind::Num) secretValues.insert(jsToString(v));
  }

  void noteSecretFields(const Value& v, const std::string& form) {
    if (v.kind == Kind::Arr) {
      for (const auto& e : *v.arr) noteSecretFields(e, form);
      return;
    }
    if (v.kind != Kind::Comp) return;
    std::string nForm = form;
    if (v.s == roles.form) {
      const Value* n = v.get(roles.formNameProp);
      if (n && n->kind == Kind::Str) nForm = n->s;
    }
    if (isSecretInput(v)) {
      const Value* name = v.get(roles.inputNameProp);
      if (name && name->kind == Kind::Str) secretFields.insert({nForm, name->s});
      if (const Value* value = v.get(roles.inputValueProp)) {
        if (value->kind == Kind::Binding) secretVars.insert(value->s);
        else noteValue(*value);
      }
    }
    for (const auto& kv : *v.obj) noteSecretFields(kv.second, nForm);
  }

  // Records the password fields of the tree and what they and their variables hold right now.
  void noteSecrets() {
    if (cur.hasRoot) noteSecretFields(cur.root, "");
    for (const auto& kv : cur.state)
      if (secretVars.count(kv.first)) noteValue(kv.second);
    for (const auto& [form, field] : secretFields) {
      auto typed = fieldsByForm.find(form);
      if (typed == fieldsByForm.end() || !typed->second.contains(field)) continue;
      const json& fv = typed->second[field];
      if (fv.is_object() && fv.contains("value")) noteValue(fromJson(fv["value"]));
    }
  }

  // The state values that stand in for the passwords while event arguments are read.
  std::map<std::string, Value> maskedState() const {
    std::map<std::string, Value> out;
    for (const auto& kv : cur.state)
      if (secretVars.count(kv.first) && !kv.second.isNull() && !(kv.second.kind == Kind::Str && kv.second.s.empty()))
        out[kv.first] = Value::str(mask());
    return out;
  }

  // `strict`: the text was not read with the masks, so even a short password inside it counts.
  bool leaks(const std::string& s, bool strict) const {
    for (const auto& secret : secretValues)
      if (s == secret || ((strict || secret.size() >= 4) && s.find(secret) != std::string::npos)) return true;
    return false;
  }

  bool holdsSecret(const json& j, bool strict) const {
    if (j.is_string()) return leaks(j.get<std::string>(), strict);
    if (j.is_structured())
      for (const auto& item : j)
        if (holdsSecret(item, strict)) return true;
    return false;
  }

  void redact(json& j, bool strict) const {
    if (j.is_string()) {
      if (leaks(j.get<std::string>(), strict)) j = mask();
    } else if (j.is_structured()) {
      for (auto& item : j) redact(item, strict);
    }
  }

  // True when the value a @Set writes is made from a password.
  bool setsSecret(const ActionStep& st) {
    const Value value = st.args.size() > 1 ? st.args[1] : Value::null();
    const std::map<std::string, Value> masks = maskedState();
    ActionStep real = st, masked = st;
    const bool read = !masks.empty() && stream.reevaluate(real) && stream.reevaluate(masked, masks);
    if (read && real.args.size() > 1 && masked.args.size() > 1 &&
        openui::toJson(real.args[1]) != openui::toJson(masked.args[1]))
      return true;
    return holdsSecret(openui::toJson(value), !read);
  }

  // ───────── tools ─────────

  static json argsJson(const Value& args) {
    json j = toJson(args);
    return j.is_object() ? j : json::object();
  }

  // Returns true when the tool exists and ran.
  bool callTool(const ToolCallSpec& spec, json& result) {
    json args = argsJson(spec.args);
    bool ok = false;
    try {
      ok = tools && tools(spec.tool, args, result);
    } catch (...) {  // a throwing host tool becomes runtime-error, never a crash (K4)
      errors.push_back({"runtime-error", spec.id, spec.tool});
      return false;
    }
    if (!ok) {
      errors.push_back({"tool-not-found", spec.id, spec.tool});
      return false;
    }
    calls.push_back({spec.tool, std::move(args)});
    return true;
  }

  static std::string argsKey(const Value& args) {
    return argsJson(args).dump(-1, ' ', false, json::error_handler_t::replace);
  }

  void fetchQuery(const ToolCallSpec& q) {
    lastQueryKey[q.id] = q.tool + "\n" + argsKey(q.args);
    json result;
    if (callTool(q, result)) stream.setResolved(q.id, fromJson(result));
    // A failed fetch keeps the previous result, or the defaults before the first one.
  }

  // Queries run when the stream ends and again when the arguments they read change (6.1).
  void runQueries() {
    for (int pass = 0; pass < 8; ++pass) {
      bool ran = false;
      std::vector<ToolCallSpec> queries = cur.queries;
      for (const auto& q : queries) {
        std::string key = q.tool + "\n" + argsKey(q.args);
        auto it = lastQueryKey.find(q.id);
        if (it != lastQueryKey.end() && it->second == key) continue;
        fetchQuery(q);
        ran = true;
      }
      if (!ran) break;
      refresh();
    }
  }

  static Value mutationState(const char* status, Value data, Value error) {
    Value o = Value::object();
    o.set("status", Value::str(status));
    o.set("data", std::move(data));
    o.set("error", std::move(error));
    return o;
  }

  // Runs a mutation. Returns false when it failed (the rest of the plan stops).
  bool runMutation(const std::string& id) {
    if (runningMutations.count(id)) return true;  // while loading, a second run is rejected
    const ToolCallSpec* found = nullptr;
    for (const auto& m : cur.mutations)
      if (m.id == id) found = &m;
    if (!found) return true;
    ToolCallSpec spec = *found;  // `cur` is replaced below
    runningMutations.insert(id);
    stream.setResolved(id, mutationState("loading", Value::null(), Value::null()));
    json result;
    bool ok = callTool(spec, result);
    runningMutations.erase(id);
    if (ok) {
      stream.setResolved(id, mutationState("success", fromJson(result), Value::null()));
    } else {
      Value err = Value::object();
      err.set("code", Value::str("tool-not-found"));
      err.set("message", Value::str("Tool \"" + spec.tool + "\" was not found"));
      stream.setResolved(id, mutationState("error", Value::null(), std::move(err)));
    }
    refresh();
    return ok;
  }

  // ───────── the mounted tree ─────────

  struct Found {
    Value comp;  // a copy: the tree is replaced by every refresh
    bool inForm = false;
    std::string formName;
    bool hasFieldOverrides = false;
    json fieldOverrides = json::object();
  };

  struct FieldInfo {
    std::string name;
    std::string type;     // component name, empty for a field that is not in the tree
    std::string binding;  // bound $variable, empty when unbound
    Value current;
    json rules;
    bool hasRules = false;
    std::string componentType;
  };

  static std::string lowerAscii(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
  }

  // ───────── values of choice groups and sliders ─────────

  const std::string* checkItemType(const std::string& component) const {
    for (const auto& [group, item] : roles.checkGroups)
      if (group == component) return &item;
    return nullptr;
  }

  bool holdsStructuredValue(const std::string& component) const {
    return checkItemType(component) || component == roles.radioGroup || component == roles.slider;
  }

  // What the component holds when `raw` is what was bound, picked or written as its value (null: nothing).
  Value fieldValue(const Value& comp, const Value& raw) const {
    if (const std::string* itemType = checkItemType(comp.s)) {
      Value out = Value::object();
      const Value* items = comp.get("items");
      if (!items || items->kind != Kind::Arr) return out;
      for (const auto& item : *items->arr) {
        const Value* name = item.kind == Kind::Comp && item.s == *itemType ? item.get("name") : nullptr;
        if (!name || name->kind != Kind::Str) continue;
        const Value* mine = raw.kind == Kind::Obj ? raw.get(name->s) : nullptr;
        if (!mine || mine->isNull()) mine = item.get("defaultChecked");
        out.set(name->s, Value::boolean(mine && mine->kind == Kind::Bool && mine->b));
      }
      return out;
    }
    if (!raw.isNull() && comp.s == roles.radioGroup) return raw;
    const Value* fallback = comp.get("defaultValue");
    if (comp.s == roles.radioGroup) return fallback && !fallback->isNull() ? *fallback : Value::str("");
    // A slider: the reference holds a list, one number per knob.
    for (const Value* v : {&raw, fallback}) {
      if (!v) continue;
      if (v->kind == Kind::Arr && !v->arr->empty()) return *v;
      if (v->kind == Kind::Num) {
        Value out = Value::array();
        out.arr->push_back(*v);
        return out;
      }
    }
    Value out = Value::array();
    const Value* lowest = comp.get("min");
    out.arr->push_back(Value::number(lowest && lowest->kind == Kind::Num ? lowest->n : 0));
    return out;
  }

  // Section 5.4 applied to what a field holds.
  Validation validate(const FieldInfo& fi) const {
    const json value = toJson(fi.current);
    if (checkItemType(fi.type)) {
      json rules = json::object();
      if (fi.rules.contains("required")) rules["required"] = fi.rules["required"];
      bool any = false;
      for (const auto& box : value) any = any || box == true;
      return validateField(rules, any ? value : json::object());
    }
    if (fi.type == roles.slider && value.is_array() && !value.empty()) {
      json rules = fi.rules;
      for (const char* textRule : {"email", "url", "minLength", "maxLength", "pattern"}) rules.erase(textRule);
      for (const auto& number : value) {
        const Validation v = validateField(rules, number);
        if (!v.valid) return v;
      }
      return {};
    }
    return validateField(fi.rules, value);
  }

  // Collects the inputs of one form (or the page-level inputs) with the value
  // each one currently reads: a value supplied by the caller, then the bound
  // state value (typing writes it, @Set and @Reset change it), then the typed
  // text, then the literal initial value, then an empty string.
  void collectInputs(const Value& v, bool inForm, const std::string& form, const Found& ctx,
                     std::vector<FieldInfo>& out) const {
    if (v.kind == Kind::Arr) {
      for (const auto& e : *v.arr) collectInputs(e, inForm, form, ctx, out);
      return;
    }
    if (v.kind != Kind::Comp) return;
    bool nIn = inForm;
    std::string nForm = form;
    if (v.s == roles.form) {
      const Value* n = v.get(roles.formNameProp);
      if (n && n->kind == Kind::Str) { nIn = true; nForm = n->s; }
    }
    bool wanted = ctx.inForm ? (nIn && nForm == ctx.formName) : !nIn;
    if (wanted && isInput(v)) {
      const Value* name = v.get(roles.inputNameProp);
      if (name && name->kind == Kind::Str) {
        FieldInfo fi;
        fi.name = name->s;
        fi.type = v.s;
        fi.componentType = lowerAscii(v.s);
        const bool structured = holdsStructuredValue(v.s);
        fi.current = structured ? Value::null() : Value::str("");
        const Value* pv = v.get(roles.inputValueProp);
        if (pv && pv->kind == Kind::Binding) fi.binding = pv->s;
        auto typedForm = fieldsByForm.find(ctx.inForm ? ctx.formName : "");
        if (ctx.hasFieldOverrides && ctx.fieldOverrides.contains(fi.name)) {
          const json& fv = ctx.fieldOverrides[fi.name];
          fi.current = fv.is_object() && fv.contains("value") ? fromJson(fv["value"]) : fromJson(fv);
          if (fv.is_object() && fv.contains("componentType") && fv["componentType"].is_string())
            fi.componentType = fv["componentType"].get<std::string>();
        } else if (!fi.binding.empty()) {
          for (const auto& kv : cur.state)
            if (kv.first == fi.binding) fi.current = kv.second;
        } else if (typedForm != fieldsByForm.end() && typedForm->second.contains(fi.name)) {
          const json& fv = typedForm->second[fi.name];
          if (fv.is_object() && fv.contains("value")) fi.current = fromJson(fv["value"]);
        } else if (pv && pv->kind != Kind::Null) {
          fi.current = *pv;
        }
        if (structured) fi.current = fieldValue(v, fi.current);
        if (const Value* rv = v.get("rules")) {
          if (rv->kind == Kind::Obj) {
            fi.rules = toJson(*rv);
            fi.hasRules = true;
          }
        }
        // The rules may live under a role-specific prop name as well.
        out.push_back(std::move(fi));
      }
    }
    for (const auto& kv : *v.obj) collectInputs(kv.second, nIn, nForm, ctx, out);
  }

  std::vector<FieldInfo> fieldsFor(const Found& ctx) const {
    std::vector<FieldInfo> out;
    if (cur.hasRoot) collectInputs(cur.root, false, "", ctx, out);
    // Typed or supplied fields that are not in the tree still count.
    auto addExtra = [&](const json& fields) {
      for (auto it = fields.begin(); it != fields.end(); ++it) {
        bool known = false;
        for (const auto& fi : out)
          if (fi.name == it.key()) known = true;
        if (known) continue;
        FieldInfo fi;
        fi.name = it.key();
        fi.componentType = "input";
        fi.current = Value::str("");
        if (it.value().is_object() && it.value().contains("value")) fi.current = fromJson(it.value()["value"]);
        out.push_back(std::move(fi));
      }
    };
    if (ctx.hasFieldOverrides) addExtra(ctx.fieldOverrides);
    auto typed = fieldsByForm.find(ctx.inForm ? ctx.formName : "");
    if (typed != fieldsByForm.end()) addExtra(typed->second);
    return out;
  }

  // Blocking form validation (5.4): a form only goes out when every field passes.
  std::vector<FieldError> invalidFields(const Found& ctx, const std::vector<ActionStep>& steps) const {
    std::vector<FieldError> out;
    if (!ctx.inForm) return out;
    bool submits = false;
    for (const auto& st : steps)
      if (st.name == "ToAssistant" || st.name == "OpenUrl" || lib.actions.count(st.name)) submits = true;
    if (!submits) return out;
    for (const auto& fi : fieldsFor(ctx)) {
      if (!fi.hasRules) continue;
      const Validation v = validate(fi);
      if (!v.valid) out.push_back({fi.name, v.failedRule, fi.rules.value(v.failedRule, json())});
    }
    return out;
  }

  // The Button instance `site` in the current tree, with its enclosing form.
  bool findSite(const Value& v, const std::string& site, bool inForm, const std::string& form, Found& out) const {
    if (v.kind == Kind::Arr) {
      for (const auto& e : *v.arr)
        if (findSite(e, site, inForm, form, out)) return true;
      return false;
    }
    if (v.kind != Kind::Comp) return false;
    bool nIn = inForm;
    std::string nForm = form;
    if (v.s == roles.form) {
      const Value* n = v.get(roles.formNameProp);
      if (n && n->kind == Kind::Str) { nIn = true; nForm = n->s; }
    }
    if (v.s == roles.button && v.site == site) {
      out.comp = v;
      out.inForm = nIn;
      out.formName = nForm;
      return true;
    }
    for (const auto& kv : *v.obj)
      if (findSite(kv.second, site, nIn, nForm, out)) return true;
    return false;
  }

  bool isInput(const Value& c) const {
    return std::find(roles.inputs.begin(), roles.inputs.end(), c.s) != roles.inputs.end();
  }

  bool findIn(const Value& v, const std::string& id, bool wantButton, bool inForm, const std::string& form, Found& out) const {
    if (v.kind == Kind::Arr) {
      for (const auto& e : *v.arr)
        if (findIn(e, id, wantButton, inForm, form, out)) return true;
      return false;
    }
    if (v.kind != Kind::Comp) return false;
    if (v.origin == id && (wantButton ? v.s == roles.button : isInput(v))) {
      out.comp = v;
      out.inForm = inForm;
      out.formName = form;
      return true;
    }
    bool nIn = inForm;
    std::string nForm = form;
    if (v.s == roles.form) {
      const Value* n = v.get(roles.formNameProp);
      if (n && n->kind == Kind::Str) { nIn = true; nForm = n->s; }
    }
    for (const auto& kv : *v.obj)
      if (findIn(kv.second, id, wantButton, nIn, nForm, out)) return true;
    return false;
  }

  bool find(const std::string& id, bool wantButton, Found& out) const {
    return cur.hasRoot && findIn(cur.root, id, wantButton, false, "", out);
  }

  // ───────── events ─────────

  json formStateFor(const Found& f) const {
    json o = json::object();
    // Fields left at their initial value are included next to typed fields. Secrets are left out.
    json fields = json::object();
    for (const auto& fi : fieldsFor(f)) {
      if (secretFields.count({f.inForm ? f.formName : "", fi.name}) || secretVars.count(fi.binding)) continue;
      json entry = json::object();
      entry["value"] = toJson(fi.current);
      entry["componentType"] = fi.componentType;
      fields[fi.name] = std::move(entry);
    }
    if (f.inForm) {
      o[f.formName] = std::move(fields);
      return o;
    }
    for (const auto& kv : cur.state)
      if (!kv.first.empty() && kv.first[0] == '$' && !secretVars.count(kv.first)) o[kv.first] = toJson(kv.second);
    for (auto it = fields.begin(); it != fields.end(); ++it) o[it.key()] = it.value();
    return o;
  }

  void emit(HostEvent ev, const Found& f, bool strict) {
    ev.hasFormName = f.inForm;
    ev.formName = f.formName;
    ev.formState = formStateFor(f);
    redact(ev.formState, false);
    redact(ev.params, strict);
    if (leaks(ev.humanFriendlyMessage, strict)) ev.humanFriendlyMessage = mask();
    events.push_back(std::move(ev));
  }

  static std::string textOf(const Value& v) { return v.kind == Kind::Null ? std::string() : jsToString(v); }

  std::vector<ActionStep> stepsOf(const Value& button) const {
    std::vector<ActionStep> out;
    const Value* a = button.get(roles.buttonActionProp);
    if (a && a->kind == Kind::Action) return *a->steps;
    if (a && a->kind == Kind::Arr) {  // a plain list of actions: every element runs
      for (const auto& el : *a->arr)
        if (el.kind == Kind::Action) out.insert(out.end(), el.steps->begin(), el.steps->end());
      return out;
    }
    if (!a || a->kind == Kind::Null) {  // the reference button's default: send its label
      const Value* label = button.get(roles.buttonLabelProp);
      ActionStep st;
      st.name = "ToAssistant";
      st.args.push_back(label ? *label : Value::str(""));
      out.push_back(std::move(st));
    }
    return out;
  }

  // Runs one step. Returns false when the plan must stop.
  bool runStep(const ActionStep& st, const Found& f) {
    // What goes to the host is read with the passwords masked.
    ActionStep shown = st;
    bool strict = false;
    if (st.name != "Set" && st.name != "Reset" && st.name != "Run") {
      const std::map<std::string, Value> masks = maskedState();
      if (!masks.empty()) strict = !stream.reevaluate(shown, masks);
    }
    auto arg = [&](size_t i) { return i < shown.args.size() ? shown.args[i] : Value::null(); };
    if (st.name == "Set") {
      if (setsSecret(st)) secretVars.insert(arg(0).s);
      stream.setState(arg(0).s, arg(1));
      refresh();
      runQueries();
    } else if (st.name == "Reset") {
      for (const auto& a : st.args) stream.clearState(a.s);
      refresh();
      runQueries();
    } else if (st.name == "Run") {
      bool isQuery = false;
      for (const auto& q : cur.queries)
        if (q.id == arg(0).s) { isQuery = true; fetchQuery(q); }
      if (isQuery) {  // fetches the query again; a failed query never stops the plan
        refresh();
        runQueries();
        return true;
      }
      if (!runMutation(arg(0).s)) return false;
      runQueries();
    } else if (st.name == "ToAssistant") {
      HostEvent ev;
      ev.type = "continue_conversation";
      ev.humanFriendlyMessage = textOf(arg(0));
      if (!arg(1).isNull()) ev.params["context"] = toJson(arg(1));
      emit(std::move(ev), f, strict);
    } else if (st.name == "OpenUrl") {
      HostEvent ev;
      ev.type = "open_url";
      ev.params["url"] = toJson(arg(0));
      emit(std::move(ev), f, strict);
    } else {
      auto it = lib.actions.find(st.name);
      if (it == lib.actions.end()) return true;
      HostEvent ev;
      ev.type = st.name;
      for (size_t i = 0; i < it->second.params.size(); ++i)
        if (i < shown.args.size() && !shown.args[i].isNull()) ev.params[it->second.params[i].name] = toJson(shown.args[i]);
      emit(std::move(ev), f, strict);
    }
    return true;
  }

  std::vector<HostEvent> executeSteps(std::vector<ActionStep> steps, const Found& f, const std::string& statementId) {
    const size_t before = events.size();
    noteSecrets();  // fields typed since the last refresh
    std::vector<FieldError> invalid = invalidFields(f, steps);
    if (!invalid.empty()) {
      errors.push_back({"validation-failed", statementId, "", f.formName, std::move(invalid)});
      return {};
    }
    bool changed = false;
    for (auto& step : steps) {
      // `@Set(...)` and friends evaluate their values when they run: read the step again with the new state.
      if (changed) stream.reevaluate(step);
      if (step.name == "Set" || step.name == "Reset" || step.name == "Run") changed = true;
      if (!runStep(step, f)) break;
    }
    return std::vector<HostEvent>(events.begin() + static_cast<long>(before), events.end());
  }

  std::vector<HostEvent> executeAction(const Value& action, const ActionContext& ctx) {
    Found f;
    f.inForm = ctx.inForm;
    f.formName = ctx.formName;
    if (ctx.inForm || !ctx.fields.empty()) {
      f.hasFieldOverrides = true;
      f.fieldOverrides = ctx.fields;
    }
    std::vector<ActionStep> steps;
    if (action.kind == Kind::Comp && action.s == roles.button) {
      Found located;
      if (!ctx.inForm && !action.site.empty() && cur.hasRoot && findSite(cur.root, action.site, false, "", located)) {
        f.inForm = located.inForm;
        f.formName = located.formName;
      }
      steps = stepsOf(action);
    } else if (action.kind == Kind::Action && action.steps) {
      steps = *action.steps;
    } else if (action.kind == Kind::Arr && action.arr) {
      for (const auto& el : *action.arr)
        if (el.kind == Kind::Action && el.steps) steps.insert(steps.end(), el.steps->begin(), el.steps->end());
    } else {
      return {};
    }
    try {
      return executeSteps(std::move(steps), f, "");
    } catch (...) {
      errors.push_back({"runtime-error", "", ""});
      return {};
    }
  }

  bool click(const std::string& id) {
    Found f;
    if (!find(id, true, f)) return false;
    executeSteps(stepsOf(f.comp), f, id);
    return true;
  }

  bool enter(const std::string& id, const json& value) {
    Found f;
    if (!find(id, false, f)) return false;
    const Value* name = f.comp.get(roles.inputNameProp);
    if (name && name->kind == Kind::Str) {
      std::string type = f.comp.s;
      for (auto& c : type) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      json field = json::object();
      field["value"] = value;
      field["componentType"] = type;
      fieldsByForm[f.inForm ? f.formName : ""][name->s] = std::move(field);
    }
    const Value* v = f.comp.get(roles.inputValueProp);
    if (v && v->kind == Kind::Binding) stream.setState(v->s, fromJson(value));
    refresh();
    runQueries();
    return true;
  }
};

Session::Session(const Library& lib, ToolFn tools, SessionRoles roles)
    : impl_(std::make_unique<Impl>(lib, std::move(tools), std::move(roles))) {}
Session::~Session() = default;
void Session::feed(std::string_view chunk) { impl_->stream.feed(chunk); }
void Session::finish() {
  impl_->finished = true;
  impl_->refresh();
  impl_->runQueries();
}
bool Session::click(const std::string& id) { return impl_->click(id); }
bool Session::type(const std::string& id, const std::string& text) { return impl_->enter(id, text); }
bool Session::enter(const std::string& id, const json& value) { return impl_->enter(id, value); }
void Session::setState(const std::vector<std::pair<std::string, Value>>& values) {
  for (const auto& [name, value] : values) impl_->stream.setState(name, value);
  impl_->refresh();
  if (impl_->finished) impl_->runQueries();
}
void Session::setField(const std::string& formName, const std::string& name, const json& value,
                       const std::string& componentType) {
  impl_->fieldsByForm[formName][name] = json{{"value", value}, {"componentType", componentType}};
  impl_->noteSecrets();
}
void Session::markSecret(const std::string& stateName) {
  impl_->secretVars.insert(stateName);
  impl_->noteSecrets();
}
std::vector<std::string> Session::secrets() const { return {impl_->secretVars.begin(), impl_->secretVars.end()}; }
std::vector<HostEvent> Session::executeAction(const Value& action) { return impl_->executeAction(action, ActionContext{}); }
std::vector<HostEvent> Session::executeAction(const Value& action, const ActionContext& context) {
  return impl_->executeAction(action, context);
}
const Result& Session::view() const { return impl_->cur; }
json Session::state() const {
  json o = json::object();
  for (const auto& kv : impl_->cur.state) o[kv.first] = toJson(kv.second);
  return o;
}
const std::vector<HostEvent>& Session::events() const { return impl_->events; }
const std::vector<ToolCall>& Session::toolCalls() const { return impl_->calls; }
const std::vector<SessionError>& Session::errors() const { return impl_->errors; }

}  // namespace openui
