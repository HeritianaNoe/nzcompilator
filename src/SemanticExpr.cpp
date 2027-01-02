#include "SemanticAnalyzer.hpp"
#include "Diagnostics.hpp"
#include "IntLiteral.hpp"
#include "Interpolation.hpp"
#include "Lexer.hpp"
#include "Parser.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <functional>

namespace nz {

void SemanticAnalyzer::checkFilterLambda(LambdaExpr* fn, const Type& elem) {
    symbols_.pushScope();
    Symbol param(SymbolKind::Variable, fn->param, elem, fn->location);
    param.initialized = true;
    symbols_.define(fn->param, param);
    analyzeExpr(fn->body.get());
    const Type result = typeOf(fn->body.get());
    if (result.kind != TypeKind::Bool && result.kind != TypeKind::Unknown)
        error(fn->location, "filter(): the lambda must give a bool, not " + typeToString(result));
    symbols_.popScope();
}

Type SemanticAnalyzer::checkMapLambda(LambdaExpr* fn, const Type& elem) {
    symbols_.pushScope();
    Symbol param(SymbolKind::Variable, fn->param, elem, fn->location);
    param.initialized = true;
    symbols_.define(fn->param, param);
    analyzeExpr(fn->body.get());
    const Type result = typeOf(fn->body.get());
    if (result.kind == TypeKind::Void)
        error(fn->location, "map(): the lambda must give a value, not void");
    else if (result.kind == TypeKind::Unknown)
        error(fn->location, "map(): the type of the lambda result is unknown");
    symbols_.popScope();
    fn->resultType = result;
    return result;
}

void SemanticAnalyzer::analyzeExpr(Expr* expr) {
    if (!expr) return;

    switch (expr->kind) {
        case ExprKind::Literal: {
            auto* lit = static_cast<LiteralExpr*>(expr);
            if (lit->litKind != LiteralExpr::LitKind::String) break;      // already typed
            if (!lit->interpolationParsed) {
                lit->interpolationParsed = true;
                bool unterminated = false;
                std::vector<size_t> offsets;
                const auto parts = splitInterpolation(lit->value, &unterminated, &offsets);
                if (unterminated)
                    error(lit->location, "Missing '}' in string interpolation (write \\{ for a literal '{')");
                size_t exprIndex = 0;
                for (auto& [isExpr, text] : parts) {
                    if (!isExpr) continue;
                    // pad the source so that diagnostics point at the expression inside the literal
                    // (location.column is the opening quote)
                    const size_t column = std::max(lit->location.column, 1) + offsets.at(exprIndex++);
                    const std::string src = std::string(std::max(lit->location.line, 1) - 1, '\n') +
                                            std::string(column, ' ') + text;
                    ExprPtr parsed;
                    Token where = lit->location;
                    where.column = static_cast<int>(column) + 1;
                    std::string why;
                    try {
                        Lexer lx(src, lit->location.file);
                        Parser ps(lx);
                        parsed = ps.parseExpression();
                        if (!ps.atEnd()) { parsed = nullptr; why = "unexpected text after the expression"; }
                    } catch (const ParseError& e) {
                        where.column = e.token.column;
                        why = e.token.type == TokenType::Eof ? "the expression is incomplete" : e.message;
                    } catch (const std::exception& e) { why = e.what(); }
                    if (!parsed)
                        error(where, "Invalid expression in string interpolation {" + text + "}: " + why +
                                     " (write \\{ for a literal '{')");
                    lit->interpolated.push_back(std::move(parsed));
                }
            }
            for (auto& part : lit->interpolated) analyzeExpr(part.get());
            break;
        }
        case ExprKind::Ident: {
            auto* id = static_cast<IdentExpr*>(expr);
            Symbol* s = symbols_.resolve(id->name);
            if (!s) {
                // Type name as static receiver (String.valueOf, Int.parseInt, …)
                // or unresolved
                static const char* builtinStatic[] = {
                    "String", "string", "Int", "Integer", "int", "Double", "double", "Math", "Base", nullptr
                };
                bool builtin = false;
                for (int i = 0; builtinStatic[i]; ++i) {
                    if (id->name == builtinStatic[i]) { builtin = true; break; }
                }
                if (!builtin && !symbols_.resolveType(id->name)) {
                    std::string hint;
                    const std::string& n = id->name;
                    if (n == "print" || n == "println" || n == "printf" || n == "echo" || n == "puts" ||
                        n == "printLn" || n == "writeln" || n == "writeLine" || n == "console")
                        hint = " (to print, use write(...))";
                    else if (n == "scan" || n == "input" || n == "scanf" || n == "gets" || n == "cin")
                        hint = " (to read a line from the keyboard, use readLine())";
                    else if (n == "None" || n == "nil" || n == "NULL" || n == "undefined")
                        hint = " (the empty value is written null)";
                    else if (n == "toString")
                        hint = " (the function was removed: use value.toString() or n.toString(Base.Hex))";
                    else if (n == "parseInt" || n == "parseDouble")
                        hint = " (the function was removed: use s." + n + "())";
                    else if (!systemHint(n).empty())
                        hint = systemHint(n);
                    else {
                        std::string s = suggestName(n);
                        if (!s.empty()) hint = " (did you mean '" + s + "'?)";
                    }
                    error(id->location, std::string(calleeContext_ ? "Undefined function '" : "Undefined identifier '") +
                                        n + "'" + hint);
                }
            } else {
                ensureInitialized(s, id->location);
                if ((s->kind == SymbolKind::Field || s->kind == SymbolKind::Method) && !s->ownerClass.empty())
                    checkMemberAccess(id->location, id->name, s->access, s->ownerClass);
            }
            break;
        }
        case ExprKind::This: {
            checkThisUsage(expr->location);
            break;
        }
        case ExprKind::Unary: {
            auto* u = static_cast<UnaryExpr*>(expr);
            // -9223372036854775808 (INT64_MIN): the positive part alone is out of range, the negation is not
            if (u->op == TokenType::Minus && u->operand->kind == ExprKind::Literal) {
                auto* lit = static_cast<LiteralExpr*>(u->operand.get());
                if (lit->litKind == LiteralExpr::LitKind::Int && lit->value == "9223372036854775808") break;
            }
            analyzeExpr(u->operand.get());
            if (u->op == TokenType::PlusPlus || u->op == TokenType::MinusMinus) {
                checkConstAssignment(u->operand.get(), u->location);
                if (u->operand->kind == ExprKind::Index &&
                    isMapType(typeOf(static_cast<IndexExpr*>(u->operand.get())->object.get())))
                    error(u->location, "++ / -- is not supported on a Map entry: write m[k] = m[k] + 1");
            }
            {
                Type ot = typeOf(u->operand.get());
                const std::string opName = u->location.lexeme;
                if (isKnownPrimitive(ot)) {
                    if (u->op == TokenType::Not && ot.kind != TypeKind::Bool)
                        error(u->location, "Operator '!' needs a bool operand, got " + typeToString(ot) +
                                           (isNumeric(ot) ? " (compare it instead, e.g. x == 0)" : ""));
                    else if (u->op == TokenType::Minus && !isNumeric(ot))
                        error(u->location, "Operator '-' needs a number, got " + typeToString(ot));
                    else if (u->op == TokenType::BitNot && ot.kind != TypeKind::Int)
                        error(u->location, "Operator '~' needs an int, got " + typeToString(ot));
                    else if ((u->op == TokenType::PlusPlus || u->op == TokenType::MinusMinus) && !isNumeric(ot))
                        error(u->location, "Operator '" + opName + "' needs a number variable, got " + typeToString(ot));
                }
            }
            break;
        }
        case ExprKind::Binary: {
            auto* b = static_cast<BinaryExpr*>(expr);
            analyzeExpr(b->left.get());
            analyzeExpr(b->right.get());
            // Simple type check for arithmetic
            Type lt = typeOf(b->left.get());
            Type rt = typeOf(b->right.get());
            const std::string op = b->location.lexeme;
            auto bad = [&](const std::string& why) {
                error(b->location, "Operator '" + op + "' cannot be applied to " + typeToString(lt) + " and " +
                                   typeToString(rt) + (why.empty() ? "" : ": " + why));
            };
            auto isNumericArray = [](const Type& t) {
                return t.kind == TypeKind::Array && t.element &&
                       (t.element->kind == TypeKind::Int || t.element->kind == TypeKind::Double);
            };
            const bool lk = isKnownPrimitive(lt), rk = isKnownPrimitive(rt);
            switch (b->op) {
                case TokenType::Plus:
                    if (lk && rk && lt.kind != TypeKind::String && rt.kind != TypeKind::String &&
                        !(isNumeric(lt) && isNumeric(rt)) &&
                        !((isNumericArray(lt) && isNumeric(rt)) || (isNumericArray(rt) && isNumeric(lt))))
                        bad("'+' adds numbers, concatenates strings, or applies element-wise to int[]/double[] and a scalar");
                    break;
                case TokenType::Minus: case TokenType::Star: case TokenType::Slash: case TokenType::Percent:
                    if ((isNumeric(lt) && isNumeric(rt)) ||
                        (isNumericArray(lt) && isNumeric(rt)) ||
                        (isNumericArray(rt) && isNumeric(lt))) {
                        // ok: numbers, or numeric array ±*/ scalar
                    } else if ((lt.kind == TypeKind::Array && isNumeric(rt)) || (rt.kind == TypeKind::Array && isNumeric(lt))) {
                        bad("element-wise '" + op + "' only works on int[] or double[] (not " +
                            typeToString(lt.kind == TypeKind::Array ? lt : rt) + ")");
                    } else {
                        bad("both operands must be numbers, or a numeric array (int[]/double[]) and a scalar" +
                            std::string(lt.kind == TypeKind::String || rt.kind == TypeKind::String
                                        ? " (convert a string with s.parseInt() / s.parseDouble())" : ""));
                    }
                    break;
                case TokenType::Lt: case TokenType::Le: case TokenType::Gt: case TokenType::Ge:
                    if (lk && rk && !((isNumeric(lt) && isNumeric(rt)) ||
                                      (lt.kind == TypeKind::String && rt.kind == TypeKind::String)))
                        bad("compare two numbers or two strings");
                    break;
                case TokenType::AndAnd: case TokenType::OrOr:
                    if ((lk && lt.kind != TypeKind::Bool) || (rk && rt.kind != TypeKind::Bool))
                        bad("both sides must be bool (use a comparison such as x != 0)");
                    break;
                case TokenType::EqEq: case TokenType::NotEq: {
                    auto neverNull = [](const Type& t) {
                        return t.kind == TypeKind::Int || t.kind == TypeKind::Double || t.kind == TypeKind::Bool;
                    };
                    if ((lt.kind == TypeKind::Null && neverNull(rt)) || (rt.kind == TypeKind::Null && neverNull(lt))) {
                        error(b->location, "Cannot compare " + typeToString(neverNull(lt) ? lt : rt) + " with null using '" + op +
                                           "': an int, double or bool is never null (only strings, arrays and objects can be null)");
                        break;
                    }
                    if (lk && rk && !typesCompatible(lt, rt))
                        error(b->location, "Cannot compare " + typeToString(lt) + " with " + typeToString(rt) +
                                           " using '" + op + "': the types are different");
                    break;
                }
                case TokenType::BitAnd: case TokenType::BitOr: case TokenType::BitXor:
                    if ((lk && rk) && !((lt.kind == TypeKind::Int && rt.kind == TypeKind::Int) ||
                                        (lt.kind == TypeKind::Bool && rt.kind == TypeKind::Bool)))
                        bad("bitwise operators work on two ints");
                    break;
                case TokenType::Shl: case TokenType::Shr:
                    if (b->right->kind == ExprKind::Literal) {
                        const auto* count = static_cast<const LiteralExpr*>(b->right.get());
                        unsigned long long n = 0; int base = 10;
                        if (count->litKind == LiteralExpr::LitKind::Int && parseIntLiteral(count->value, n, base) && n > 63)
                            warn(b->right->location, "shift count " + count->value + " is larger than 63: only its low 6 bits are used");
                    }
                    if ((lk && lt.kind != TypeKind::Int) || (rk && rt.kind != TypeKind::Int))
                        bad("shift operators work on ints");
                    break;
                default: break;
            }
            // constant division by zero: it always throws at runtime
            if ((b->op == TokenType::Slash || b->op == TokenType::Percent) && b->right->kind == ExprKind::Literal) {
                auto* lit = static_cast<LiteralExpr*>(b->right.get());
                if (lit->litKind == LiteralExpr::LitKind::Int || lit->litKind == LiteralExpr::LitKind::Double) {
                    try {
                        if (std::stod(lit->value) == 0.0)
                            warn(b->location, "Division by zero: this operation always throws 'division by zero' at runtime");
                    } catch (...) {}
                }
            }
            break;
        }
        case ExprKind::Assign: {
            auto* a = static_cast<AssignExpr*>(expr);
            analyzeExpr(a->target.get());
            lowerMapLiteral(typeOf(a->target.get()), a->value);     // m = {k: v};
            analyzeExpr(a->value.get());
            checkConstAssignment(a->target.get(), a->location);
            if (a->target->kind == ExprKind::Member) {
                auto* tm = static_cast<MemberExpr*>(a->target.get());
                const Type owner = typeOf(tm->object.get());
                if (tm->member == "length" && (owner.kind == TypeKind::Array || owner.kind == TypeKind::String))
                    error(a->location, "'" + tm->member + "' is read-only");
            }
            if (a->target->kind == ExprKind::Index && a->location.type != TokenType::Assign &&
                isMapType(typeOf(static_cast<IndexExpr*>(a->target.get())->object.get())))
                error(a->location, "Compound assignment is not supported on a Map entry: write m[k] = m[k] + value");
            if (a->target->kind == ExprKind::Index &&
                typeOf(static_cast<IndexExpr*>(a->target.get())->object.get()).kind == TypeKind::String)
                error(a->location, "A string is immutable: s[i] is read-only");
            markMutated(a->target.get());          // `a = [...]` changes the length of array `a`
            if (a->value->kind == ExprKind::Ident) markMutated(a->value.get());   // alias

            Type tt = typeOf(a->target.get());
            Type vt = typeOf(a->value.get());
            if (!isAssignable(tt, vt)) {
                bool atValue = a->value->kind == ExprKind::Literal || a->value->kind == ExprKind::Ident;
                std::string what = a->target->kind == ExprKind::Ident
                    ? " to variable '" + static_cast<IdentExpr*>(a->target.get())->name + "' of type "
                    : " to a target of type ";
                error(atValue ? a->value->location : a->location,
                      "Cannot assign " + typeToString(vt) + what + typeToString(tt) + mismatchHint(tt, vt));
            }
            if ((a->location.type == TokenType::SlashEq || a->location.type == TokenType::PercentEq) &&
                a->value->kind == ExprKind::Literal) {
                auto* lit = static_cast<LiteralExpr*>(a->value.get());
                if (lit->litKind == LiteralExpr::LitKind::Int || lit->litKind == LiteralExpr::LitKind::Double) {
                    try {
                        if (std::stod(lit->value) == 0.0)
                            warn(a->location, "Division by zero: this operation always throws 'division by zero' at runtime");
                    } catch (...) {}
                }
            }
            break;
        }
        case ExprKind::Call: {
            {   // filter(x => cond) and map(x => value) on arrays and lists
                auto* call = static_cast<CallExpr*>(expr);
                auto* mem = call->callee->kind == ExprKind::Member
                                ? static_cast<MemberExpr*>(call->callee.get()) : nullptr;
                if (mem && (mem->member == "filter" || mem->member == "map")) {
                    const std::string op = mem->member;
                    analyzeExpr(mem->object.get());   // first: it may be toList() or another map()
                    const Type ot = typeOf(mem->object.get());
                    const bool isList = ot.name == "List" && ot.typeArgs.size() == 1;
                    if (ot.kind == TypeKind::Array || isList) {
                        if (call->args.size() != 1 || call->args[0]->kind != ExprKind::Lambda) {
                            error(call->location, op == "map" ? "map() expects one lambda, e.g. map(n => n * 2)"
                                                            : "filter() expects one lambda, e.g. filter(n => n < 3)");
                            break;
                        }
                        const Type elem = isList ? ot.typeArgs[0] : (ot.element ? *ot.element : Type());
                        if (elem.kind == TypeKind::Unknown) {
                            error(call->location, op + "(): the element type is unknown");
                            break;
                        }
                        auto* lambda = static_cast<LambdaExpr*>(call->args[0].get());
                        Type resultElem = elem;
                        if (op == "map") resultElem = checkMapLambda(lambda, elem);
                        else checkFilterLambda(lambda, elem);
                        if (isList) {   // becomes List<T>().__fill(list.__items().filter(lambda)), already checked
                            const Token at = call->location;
                            auto items = std::make_unique<CallExpr>(at,
                                std::make_unique<MemberExpr>(at, std::move(mem->object), "__items"),
                                std::vector<ExprPtr>{});
                            auto filtered = std::make_unique<CallExpr>(at,
                                std::make_unique<MemberExpr>(at, std::move(items), op), std::move(call->args));
                            auto ctor = std::make_unique<ConstructExpr>(at, "List", std::vector<ExprPtr>{});
                            ctor->typeArgs = {resultElem};          // map() may change List<int> into List<string>
                            analyzeExpr(ctor.get());
                            call->args.clear();
                            call->args.push_back(std::move(filtered));
                            call->callee = std::make_unique<MemberExpr>(at, std::move(ctor), "__fill");
                        }
                        break;
                    }
                }
            }

            {   // `array.toList()` becomes List<T>().__fill(array) (class of nz.collections)
                auto* call = static_cast<CallExpr*>(expr);
                if (call->callee->kind == ExprKind::Member) {
                    auto* mem = static_cast<MemberExpr*>(call->callee.get());
                    if (mem->member == "toList" &&
                        typeOf(mem->object.get()).kind == TypeKind::Array) {
                        if (!call->args.empty())
                            error(call->location, mem->member + "() takes no argument");
                        else {
                            const Type at = typeOf(mem->object.get());
                            Symbol* list = symbols_.resolveType("List");
                            if (!list) {
                                error(call->location, mem->member + "() returns a List<T>: add 'import nz.collections;'");
                            } else if (at.element && at.element->kind != TypeKind::Unknown) {
                                auto ctor = std::make_unique<ConstructExpr>(call->location, "List", std::vector<ExprPtr>{});
                                ctor->typeArgs = {*at.element};
                                call->args.push_back(std::move(mem->object));
                                call->callee = std::make_unique<MemberExpr>(call->location, std::move(ctor), "__fill");
                            } else {
                                error(call->location, mem->member + "(): the element type of this array is unknown");
                            }
                        }
                    }
                }
            }

            auto* c = static_cast<CallExpr*>(expr);
            bool calleeDone = false;
            if (c->callee->kind == ExprKind::Ident) {
                auto* id = static_cast<IdentExpr*>(c->callee.get());
                if (!symbols_.resolve(id->name) && !symbols_.resolveType(id->name)) {
                    // reuse the identifier message, worded as a function
                    calleeContext_ = true;
                    analyzeExpr(c->callee.get());
                    calleeContext_ = false;
                    calleeDone = true;
                }
            }
            if (!calleeDone) {
                const auto savedCallee = calleeNode_;   // a.f().length(): the inner call must not reset the outer one
                calleeNode_ = c->callee.get();
                analyzeExpr(c->callee.get());
                calleeNode_ = savedCallee;
            }
            if (c->callee->kind == ExprKind::Member) {       // const Map: read only
                auto* cm = static_cast<MemberExpr*>(c->callee.get());
                if (cm->object->kind == ExprKind::Ident &&
                    (cm->member == "put" || cm->member == "remove" || cm->member == "tryRemove" ||
                     cm->member == "clear" || cm->member == "putAll")) {
                    const std::string& n = static_cast<IdentExpr*>(cm->object.get())->name;
                    Symbol* s = symbols_.resolve(n);
                    if (s && s->isConst && isMapType(s->type))
                        error(c->location, "Cannot modify const Map '" + n + "' with " + cm->member + "()");
                }
            }
            for (auto& arg : c->args) {
                analyzeExpr(arg.get());
                markMutated(arg.get());            // an array passed to a function may be resized there
            }
            if (c->callee->kind == ExprKind::Member)
                markMutated(static_cast<MemberExpr*>(c->callee.get())->object.get());   // a.add(...), a.remove(...)
            if (c->callee->kind == ExprKind::Member) {
                auto* cm = static_cast<MemberExpr*>(c->callee.get());
                Type at = typeOf(cm->object.get());
                if (at.kind == TypeKind::Class && at.name == "ThreadPool" &&
                    cm->member == "submit" && symbols_.resolveType("ThreadPool")) {
                    if (c->args.empty() || c->args[0]->kind != ExprKind::Ident) {
                        error(c->location, "ThreadPool.submit(function, args...) expects a top-level function name first");
                    } else {
                        const std::string& taskName = static_cast<IdentExpr*>(c->args[0].get())->name;
                        std::vector<Symbol*> tasks;
                        symbols_.resolveAll(taskName, tasks);
                        tasks.erase(std::remove_if(tasks.begin(), tasks.end(),
                            [](Symbol* s) { return !s || s->kind != SymbolKind::Function; }), tasks.end());
                        if (tasks.size() != 1 || !tasks[0]->declNode ||
                            tasks[0]->declNode->kind != DeclKind::Function) {
                            error(c->args[0]->location,
                                  "ThreadPool.submit requires one unambiguous top-level function (overloads are not supported)");
                        } else {
                            auto* task = static_cast<FunctionDecl*>(tasks[0]->declNode);
                            if (task->returnType.kind != TypeKind::Void)
                                error(c->args[0]->location, "ThreadPool.submit task must return void");
                            const size_t given = c->args.size() - 1;
                            size_t required = 0;
                            for (const Param& param : task->params) if (!param.defaultValue) ++required;
                            if (given < required || given > task->params.size()) {
                                error(c->location, "wrong number of arguments for ThreadPool task '" + taskName + "'");
                            } else {
                                for (size_t i = 0; i < given; ++i) {
                                    Type actual = typeOf(c->args[i + 1].get());
                                    const Type& expected = task->params[i].type;
                                    if (!isAssignable(expected, actual))
                                        error(c->args[i + 1]->location,
                                              "ThreadPool task argument " + std::to_string(i + 1) + " has type " +
                                              typeToString(actual) + " but expects " + typeToString(expected) +
                                              mismatchHint(expected, actual));
                                }
                            }
                        }
                    }
                }
                // Int.xxx / Double.xxx statics do not exist (they used to compile and yield null)
                if (cm->object->kind == ExprKind::Ident) {
                    const std::string& t = static_cast<IdentExpr*>(cm->object.get())->name;
                    const bool numType = t == "Int" || t == "Integer" || t == "int" || t == "Double" || t == "double";
                    if (numType && !symbols_.resolve(t) && !symbols_.resolveType(t)) {
                        const std::string& m = cm->member;
                        std::string hint;
                        if (m == "parseInt" || m == "parseDouble") hint = " (use s." + m + "())";
                        else if (m == "toBinaryString") hint = " (use n.toString(Base.Bin))";
                        else if (m == "toHexString") hint = " (use n.toString(Base.Hex))";
                        else if (m == "toOctalString") hint = " (use n.toString(Base.Oct))";
                        error(c->location, "'" + t + "." + m + "()' does not exist" + hint);
                    }
                }
                // int / double / bool values: only a small set of conversion methods
                const bool isValue = cm->object->kind != ExprKind::Ident ||
                                     symbols_.resolve(static_cast<IdentExpr*>(cm->object.get())->name);
                if (isValue && (at.kind == TypeKind::Int || at.kind == TypeKind::Double || at.kind == TypeKind::Bool)) {
                    const std::string& mem = cm->member;
                    const size_t n = c->args.size();
                    bool ok = false;
                    if (mem == "toString") {
                        if (at.kind == TypeKind::Int) ok = (n == 0 || n == 1);
                        else ok = (n == 0);   // double / bool
                    } else if (at.kind == TypeKind::Double && mem == "toInteger" && n == 0) {
                        ok = true;
                    }
                    if (!ok)
                        error(c->location, typeToString(at) + " has no method '" + mem + "()'");
                    else if (at.kind == TypeKind::Int && mem == "toString" && n == 1) {
                        Type bt = typeOf(c->args[0].get());
                        if (bt.kind != TypeKind::Int && bt.kind != TypeKind::Unknown)
                            error(c->args[0]->location, "int.toString(base) expects Base.Bin / Oct / Dec / Hex");
                    }
                }
                // an unknown string method would silently yield the string itself (garbage, then a crash)
                if (isValue && at.kind == TypeKind::String) {
                    static const std::map<std::string, std::pair<size_t, size_t>> methods = {   // min, max args
                        {"getMessage", {0, 0}}, {"getName", {0, 0}}, {"toString", {0, 0}},
                        {"startsWith", {1, 1}}, {"endsWith", {1, 1}}, {"substring", {1, 2}},
                        {"indexOf", {1, 2}}, {"lastIndexOf", {1, 1}}, {"toLowerCase", {0, 0}},
                        {"toUpperCase", {0, 0}}, {"trim", {0, 0}}, {"isEmpty", {0, 0}}, {"length", {0, 0}},
                        {"contains", {1, 1}}, {"replace", {2, 2}}, {"replaceAll", {2, 2}}, {"split", {1, 1}},
                        {"padLeft", {1, 2}}, {"padRight", {1, 2}}, {"repeat", {1, 1}},
                        {"left", {1, 1}}, {"right", {1, 1}}, {"reverse", {0, 0}}, {"toChar", {0, 0}},
                        {"parseInt", {0, 1}}, {"parseDouble", {0, 0}}, {"parseBool", {0, 0}}};
                    auto it = methods.find(cm->member);
                    if (it == methods.end())
                        error(c->location, "string has no method '" + cm->member + "()'");
                    else if (c->args.size() < it->second.first || c->args.size() > it->second.second)
                        error(c->location, "Wrong number of arguments for string." + cm->member + "()");
                }
                if (at.kind == TypeKind::Array) {
                    const std::string& f = cm->member;
                    const size_t n = c->args.size();
                    const std::string arrName = typeToString(at);
                    if (f == "add" || f == "append") {
                        if (n != 1) error(c->location, arrName + "." + f + "() takes exactly one argument (the element to add) but " +
                                                       std::to_string(n) + " were given");
                        else if (at.element) {
                            Type vt = typeOf(c->args[0].get());
                            if (vt.kind != TypeKind::Unknown && at.element->kind != TypeKind::Unknown && !isAssignable(*at.element, vt))
                                error(c->args[0]->location, "Cannot " + f + " " + typeToString(vt) + " to " + arrName +
                                      ": the elements are " + typeToString(*at.element) + mismatchHint(*at.element, vt));
                        }
                    } else if (f == "remove" || f == "removeAt") {
                        if (n != 1) error(c->location, arrName + "." + f + "() takes exactly one argument");
                        else {
                            Type it = typeOf(c->args[0].get());
                            if (f == "removeAt") {
                                if (it.kind != TypeKind::Int && it.kind != TypeKind::Unknown)
                                    error(c->args[0]->location, arrName + ".removeAt() needs an int index, got " + typeToString(it));
                            } else if (at.element && it.kind != TypeKind::Unknown && !isAssignable(*at.element, it)) {
                                error(c->args[0]->location, arrName + ".remove() expects a value of type " +
                                      typeToString(*at.element) + ", got " + typeToString(it));
                            }
                        }
                    } else if (f == "insert") {
                        if (n != 2) error(c->location, arrName + ".insert() takes two arguments: insert(index, value)");
                        else {
                            Type it = typeOf(c->args[0].get());
                            if (it.kind != TypeKind::Int && it.kind != TypeKind::Unknown)
                                error(c->args[0]->location, arrName + ".insert() needs an int index, got " + typeToString(it));
                            Type vt = typeOf(c->args[1].get());
                            if (at.element && vt.kind != TypeKind::Unknown && at.element->kind != TypeKind::Unknown &&
                                !isAssignable(*at.element, vt))
                                error(c->args[1]->location, "Cannot insert " + typeToString(vt) + " into " + arrName +
                                      ": the elements are " + typeToString(*at.element) + mismatchHint(*at.element, vt));
                        }
                    } else if (f == "reverse" || f == "sort" || f == "max" || f == "min" || f == "sum") {
                        if (n != 0) error(c->location, arrName + "." + f + "() takes no argument");
                        const TypeKind k = at.element ? at.element->kind : TypeKind::Unknown;
                        const bool number = k == TypeKind::Int || k == TypeKind::Double || k == TypeKind::Unknown;
                        if ((f == "max" || f == "min" || f == "sum") && !number)
                            error(c->location, f + "() needs an int[] or a double[], got " + arrName);
                        if (f == "sort" && !number && k != TypeKind::String && k != TypeKind::Bool)
                            error(c->location, "sort() needs an array of int, double, string or bool, got " + arrName);
                    } else if (f == "length" || f == "isEmpty") {
                        if (n != 0) error(c->location, arrName + "." + f + "() takes no argument");
                    }
                }
            }

            // obj.method(...): some overload, inherited ones included, must accept this many arguments
            if (c->callee->kind == ExprKind::Member) {
                auto* cm = static_cast<MemberExpr*>(c->callee.get());
                const Type ot = typeOf(cm->object.get());
                if ((ot.kind == TypeKind::Class || ot.kind == TypeKind::Struct) && !ot.name.empty()) {
                    MemberInfo mi;
                    lookupMember(ot.name, cm->member, mi);
                    bool fits = false;
                    for (FunctionDecl* fn : mi.methods) {
                        size_t required = 0;
                        for (size_t i = 0; i < fn->params.size(); ++i)
                            if (!fn->params[i].defaultValue) required = i + 1;
                        if (c->args.size() >= required && c->args.size() <= fn->params.size()) fits = true;
                    }
                    if (!fits && !mi.unknown && !mi.methods.empty())
                        error(c->location, "Wrong number of arguments for " + ot.name + "." + cm->member + "()");
                }
            }

            if (c->callee->kind == ExprKind::Ident) {
                auto* id = static_cast<IdentExpr*>(c->callee.get());
                std::vector<Symbol*> candidates;
                symbols_.resolveAll(id->name, candidates);
                candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                    [](Symbol* s){ return !s || s->kind != SymbolKind::Function; }), candidates.end());

                if (!candidates.empty()) {
                    Symbol* best = resolveOverload(id->name, c->args, candidates);
                    // Built-ins (write, readLine, ...) often have empty params in the symbol table
                    // and special-cased checks below — do not treat them as overload failures.
                    const bool isBuiltin = (id->name == "write" || id->name == "readLine");
                    if (!best && !isBuiltin && candidates.size() == 1)
                        best = candidates[0]; // fall back to the sole candidate for arity diagnostics
                    if (best && best->declNode && best->declNode->kind == DeclKind::Function) {
                        auto* fn = static_cast<FunctionDecl*>(best->declNode);
                        checkArguments("function " + signatureOf(fn->name, fn->params), fn->params, c->args, c->location);
                    } else if (!best && !isBuiltin && candidates.size() > 1) {
                        std::string avail;
                        for (Symbol* s : candidates) {
                            if (!avail.empty()) avail += ", ";
                            avail += signatureOf(id->name, s->params);
                        }
                        error(c->location, "No overload of '" + id->name + "' matches the given arguments. Candidates: " + avail);
                    } else if (id->name == "write") {
                        if (c->args.size() != 1)
                            error(c->location, "write() takes exactly one argument but " + std::to_string(c->args.size()) +
                                  " were given (build the text with interpolation: write(\"a={a}, b={b}\"))");
                    } else if (id->name == "readLine") {
                        if (!c->args.empty()) error(c->location, "readLine() takes no argument");
                    }
                }
            }
            break;
        }
        case ExprKind::Member: {
            auto* m = static_cast<MemberExpr*>(expr);
            analyzeExpr(m->object.get());
            if (m->member == "valueOf" && m->object->kind == ExprKind::Ident) {
                const std::string& n = static_cast<IdentExpr*>(m->object.get())->name;
                if (n == "String" || n == "string")
                    error(m->location, "String.valueOf(x) was removed: use x.toString()");
            }
            if (m->object->kind == ExprKind::Ident &&
                static_cast<IdentExpr*>(m->object.get())->name == "Base" && !symbols_.resolveType("Base") &&
                !symbols_.resolve("Base") && m->member != "Bin" && m->member != "Oct" &&
                m->member != "Dec" && m->member != "Hex") {
                error(m->location, "Unknown base 'Base." + m->member + "' (use Bin, Oct, Dec or Hex)");
            }
            if (m->object->kind == ExprKind::Ident) {
                const std::string& typeName = static_cast<IdentExpr*>(m->object.get())->name;
                if (!symbols_.resolve(typeName) && typeName == "System" &&
                    (m->member == "version" || m->member == "username" ||
                     m->member == "userhome" || m->member == "userdir"))
                    break;
                if (!symbols_.resolve(typeName) && typeName == "Platform" &&
                    (m->member == "operatingSystem" || m->member == "operatingSystemVersion" ||
                     m->member == "isWindows" || m->member == "isLinux" || m->member == "isMacOS"))
                    break;
            }
            // enum TypeName.Variant
            if (m->object->kind == ExprKind::Ident) {
                const std::string& typeName = static_cast<IdentExpr*>(m->object.get())->name;
                Symbol* ts = symbols_.resolveType(typeName);
                if (ts && ts->kind == SymbolKind::Enum && ts->declNode) {
                    auto* en = static_cast<EnumDecl*>(ts->declNode);
                    bool found = false;
                    for (const auto& v : en->variants) {
                        if (v == m->member) { found = true; break; }
                    }
                    if (!found) {
                        error(m->location, "Enum '" + typeName + "' has no variant '" + m->member + "'");
                    }
                    // valid; typeOf will return the enum type
                    break;
                }
            }
            if (m->member == "length" && calleeNode_ != expr) {
                Type ot = typeOf(m->object.get());
                if (ot.kind == TypeKind::String)
                    error(m->location, "length is a method on string: write length()");
                else if (ot.kind == TypeKind::Array)
                    error(m->location, "length is a method on arrays: write length()");
            }
            {   // arrays: length(), isEmpty, add, remove
                Type at = typeOf(m->object.get());
                if (at.kind == TypeKind::Array) {
                    // length is a method (length()), not a property
                    static const std::vector<std::string> arrayMembers = {"length", "isEmpty", "append", "add", "remove", "removeAt",
                        "insert", "reverse", "sort", "max", "min", "sum", "toList", "filter", "map"};
                    if (m->member == "push") {
                        error(m->location, "Arrays have no push(): use add(value) to add an element at the end");
                    } else if (m->member == "pop") {
                        error(m->location, "Arrays have no pop(): read the last element with a[a.length() - 1], then remove it with removeAt(a.length() - 1)");
                    } else if (m->member == "length" && calleeNode_ != expr) {
                        // already reported above
                    } else if (std::find(arrayMembers.begin(), arrayMembers.end(), m->member) == arrayMembers.end()) {
                        std::string s = closest(m->member, arrayMembers);
                        error(m->location, "Arrays have no member '" + m->member + "' (available: length(), isEmpty, add, append, insert, remove, removeAt, reverse, sort, max, min, sum, toList, filter, map)" +
                                           (s.empty() ? "" : " - did you mean '" + s + "'?"));
                    }
                }
            }
            {   // field / method existence on user-defined classes and structs
                Type ot = typeOf(m->object.get());
                if ((ot.kind == TypeKind::Class || ot.kind == TypeKind::Struct || ot.kind == TypeKind::Interface ||
                     ot.kind == TypeKind::Generic) && !ot.name.empty()) {
                    MemberInfo mi;
                    lookupMember(ot.name, m->member, mi);
                    if (!mi.found && !mi.unknown) {
                        std::string s = closest(m->member, mi.allNames);
                        error(m->location, "'" + ot.name + "' has no member '" + m->member + "'" +
                                           (s.empty() ? "" : " (did you mean '" + s + "'?)"));
                    } else if (mi.found && !mi.owner.empty()) {
                        checkMemberAccess(m->location, m->member, mi.access, mi.owner);
                    }
                }
            }
            break;
        }
        case ExprKind::Index: {
            auto* i = static_cast<IndexExpr*>(expr);
            analyzeExpr(i->object.get());
            analyzeExpr(i->index.get());
            Type ot = typeOf(i->object.get());
            if (isMapType(ot)) {
                Type kt = typeOf(i->index.get());
                if (!isAssignable(ot.typeArgs[0], kt))
                    error(i->location, "Map key must be " + typeToString(ot.typeArgs[0]) + ", got " + typeToString(kt));
                break;
            }
            if (ot.kind != TypeKind::Array && ot.kind != TypeKind::Map &&
                ot.kind != TypeKind::Unknown && ot.kind != TypeKind::String) {
                error(i->location, "Cannot index type " + typeToString(ot) + ": only arrays and strings can be indexed with [...]");
            }
            if (ot.kind == TypeKind::Array || ot.kind == TypeKind::String) {
                Type it = typeOf(i->index.get());
                if (it.kind != TypeKind::Int && it.kind != TypeKind::Unknown && it.kind != TypeKind::Null)
                    error(i->index->location.line ? i->index->location : i->location,
                          std::string(ot.kind == TypeKind::Array ? "Array" : "String") + " index must be an int, got " +
                          typeToString(it));
            }
            // constant index on an array literal variable: remember it, decided when the function ends
            if (ot.kind == TypeKind::Array && i->object->kind == ExprKind::Ident) {
                const std::string& name = static_cast<IdentExpr*>(i->object.get())->name;
                auto len = arrLen_.find(name);
                if (len != arrLen_.end()) {
                    const Expr* ix = i->index.get();
                    bool neg = false;
                    if (ix->kind == ExprKind::Unary && static_cast<const UnaryExpr*>(ix)->op == TokenType::Minus) {
                        neg = true;
                        ix = static_cast<const UnaryExpr*>(ix)->operand.get();
                    }
                    if (ix->kind == ExprKind::Literal &&
                        static_cast<const LiteralExpr*>(ix)->litKind == LiteralExpr::LitKind::Int) {
                        try {
                            unsigned long long uv = 0; int lb = 10;
                            if (!parseIntLiteral(static_cast<const LiteralExpr*>(ix)->value, uv, lb)) throw 1;
                            long long v = static_cast<long long>(uv);
                            probes_.push_back({name, neg ? -v : v, len->second, i->index->location.line ? i->index->location : i->location});
                        } catch (...) {}
                    }
                }
            }
            break;
        }
        case ExprKind::Construct: {
            auto* n = static_cast<ConstructExpr*>(expr);
            Symbol* t = symbols_.resolveType(n->typeName);
            if (!t) {
                error(n->location, "Unknown type '" + n->typeName + "' in constructor call" + systemHint(n->typeName));
            } else if (t->kind != SymbolKind::Class && t->kind != SymbolKind::Struct) {
                error(n->location, "'" + n->typeName + "' is not a constructible type");
            }
            for (auto& a : n->args) analyzeExpr(a.get());
            if (t && n->typeName == "Future" && !t->declNode) checkFutureConstruct(n);
            // Struct positional construction: Point(3, 6) maps args to fields in declaration order.
            if (t && t->kind == SymbolKind::Struct && t->declNode) {
                auto* sd = static_cast<StructDecl*>(t->declNode);
                std::vector<FieldDecl*> fields;
                for (auto& m : sd->members)
                    if (m->kind == DeclKind::Field) fields.push_back(static_cast<FieldDecl*>(m.get()));
                if (!n->args.empty() && n->args.size() != fields.size()) {
                    error(n->location, "Struct '" + n->typeName + "' expects " + std::to_string(fields.size()) +
                                       " argument" + (fields.size() == 1 ? "" : "s") + " (one per field) but got " +
                                       std::to_string(n->args.size()) + " (write " + n->typeName + "() or pass all fields)");
                } else {
                    for (size_t i = 0; i < n->args.size() && i < fields.size(); ++i) {
                        Type at = typeOf(n->args[i].get());
                        Type ft = fields[i]->type;
                        if (!isAssignable(ft, at))
                            error(n->args[i]->location, "Cannot initialize field '" + fields[i]->name +
                                  "' of type " + typeToString(ft) + " with value of type " + typeToString(at));
                    }
                }
            }
            if (t && t->kind == SymbolKind::Class && t->declNode) {
                auto* cd = static_cast<ClassDecl*>(t->declNode);
                if (cd->isAbstract && !superCalls_.count(n))
                    error(n->location, "Cannot instantiate abstract class '" + n->typeName +
                                       "' (create an instance of a concrete subclass instead)");
                std::vector<ConstructorDecl*> ctors;
                for (auto& m : cd->members)
                    if (m->kind == DeclKind::Constructor) ctors.push_back(static_cast<ConstructorDecl*>(m.get()));
                auto fits = [&](ConstructorDecl* k) {
                    size_t minA = 0;
                    for (size_t i = 0; i < k->params.size(); ++i) if (!k->params[i].defaultValue) minA = i + 1;
                    return n->args.size() >= minA && n->args.size() <= k->params.size();
                };
                if (ctors.empty()) {
                    if (!n->args.empty())
                        error(n->location, "Class '" + n->typeName + "' has no constructor taking arguments: it is called with " +
                                           std::to_string(n->args.size()) + " (write " + n->typeName + "() or add a constructor)");
                } else if (std::none_of(ctors.begin(), ctors.end(), fits)) {
                    std::string avail;
                    for (auto* k : ctors) avail += (avail.empty() ? "" : ", ") + signatureOf(n->typeName, k->params);
                    error(n->location, "No constructor of '" + n->typeName + "' takes " + std::to_string(n->args.size()) +
                                       " argument" + (n->args.size() == 1 ? "" : "s") + " (available: " + avail + ")");
                } else {
                    if (ctors.size() == 1)
                        checkArguments("constructor " + signatureOf(n->typeName, ctors[0]->params), ctors[0]->params, n->args, n->location);
                    // private / protected constructors (Java rules)
                    for (auto* k : ctors) {
                        if (!fits(k)) continue;
                        if (!canAccess(k->access, cd->name))
                            error(n->location, "Constructor of '" + n->typeName + "' has " +
                                  (k->access == AccessLevel::Private ? "private" : "protected") +
                                  " access in '" + cd->name + "'");
                        break;
                    }
                }
            }
            break;
        }
        case ExprKind::Ternary: {
            auto* t = static_cast<TernaryExpr*>(expr);
            analyzeExpr(t->cond.get());
            checkCondition(t->cond.get(), "?:", t->location);
            analyzeExpr(t->thenExpr.get());
            analyzeExpr(t->elseExpr.get());
            break;
        }
        case ExprKind::ArrayLiteral: {
            auto* a = static_cast<ArrayLiteralExpr*>(expr);
            for (auto& e : a->elements) analyzeExpr(e.get());
            for (auto& e : a->elements)        // nested arrays are written as literals: [[1, 2], [3]]
                if (e->kind != ExprKind::ArrayLiteral && typeOf(e.get()).kind == TypeKind::Array)
                    error(e->location, "An array variable cannot be an element of an array literal: "
                                       "write the values, or use add()");
            Type first;
            for (size_t k = 0; k < a->elements.size(); ++k) {
                Type et = typeOf(a->elements[k].get());
                if (!isKnownPrimitive(et)) continue;
                if (!isKnownPrimitive(first)) { first = et; continue; }
                if (!(first.kind == et.kind || (isNumeric(first) && isNumeric(et))))
                    error(a->elements[k]->location, "Array elements must all have the same type: this one is " +
                          typeToString(et) + " but the array holds " + typeToString(first));
            }
            break;
        }
        case ExprKind::MapLiteral: {
            auto* m = static_cast<MapLiteralExpr*>(expr);
            for (auto& [k, v] : m->entries) {
                analyzeExpr(k.get());
                analyzeExpr(v.get());
            }
            break;
        }
        case ExprKind::Lambda:
            error(expr->location, "A lambda (x => ...) can only be written as the argument of filter()");
            break;
        default:
            break;
    }
}

// ------------------------------------------------------------
// Generic free functions: the type of  identity(42)  is int, not T.
// T is inferred from the arguments (T, T[], List<T>, nested...). If a type parameter
// cannot be inferred the result is Unknown (codegen reports the real diagnostic).
// ------------------------------------------------------------
namespace {
bool isTypeParamRef(const Type& t, const std::vector<std::string>& tps) {
    if (t.kind != TypeKind::TypeParam && t.kind != TypeKind::Class) return false;
    if (!t.typeArgs.empty()) return false;
    return std::find(tps.begin(), tps.end(), t.name) != tps.end();
}

void unifyGeneric(const Type& param, const Type& arg, const std::vector<std::string>& tps,
                  std::map<std::string, Type>& out) {
    if (arg.kind == TypeKind::Unknown || arg.kind == TypeKind::Null) return;
    if (isTypeParamRef(param, tps)) {
        out.emplace(param.name, arg);            // first binding wins
        return;
    }
    if (param.kind == TypeKind::Array && param.element) {
        if (arg.kind == TypeKind::Array && arg.element) unifyGeneric(*param.element, *arg.element, tps, out);
        return;
    }
    if (!param.typeArgs.empty() && param.name == arg.name && param.typeArgs.size() == arg.typeArgs.size()) {
        for (size_t i = 0; i < param.typeArgs.size(); ++i)
            unifyGeneric(param.typeArgs[i], arg.typeArgs[i], tps, out);
    }
}

Type substituteGeneric(const Type& t, const std::vector<std::string>& tps,
                       const std::map<std::string, Type>& map, bool& unresolved) {
    if (isTypeParamRef(t, tps)) {
        auto it = map.find(t.name);
        if (it == map.end()) { unresolved = true; return Type(TypeKind::Unknown); }
        return it->second;
    }
    Type r = t;
    if (t.kind == TypeKind::Array && t.element)
        r.element = std::make_shared<Type>(substituteGeneric(*t.element, tps, map, unresolved));
    for (size_t i = 0; i < t.typeArgs.size(); ++i)
        r.typeArgs[i] = substituteGeneric(t.typeArgs[i], tps, map, unresolved);
    return r;
}
} // namespace

Type SemanticAnalyzer::inferGenericCallType(const FunctionDecl* fn, const CallExpr* call) {
    std::map<std::string, Type> bound;
    const size_t n = std::min(fn->params.size(), call->args.size());
    for (size_t i = 0; i < n; ++i)
        unifyGeneric(fn->params[i].type, typeOf(call->args[i].get()), fn->typeParams, bound);
    bool unresolved = false;
    Type r = substituteGeneric(fn->returnType, fn->typeParams, bound, unresolved);
    return unresolved ? Type(TypeKind::Unknown) : r;
}

Type SemanticAnalyzer::typeOf(const Expr* expr) {
    if (!expr) return makeBuiltin(TypeKind::Unknown);

    switch (expr->kind) {
        case ExprKind::Literal: {
            auto* l = static_cast<const LiteralExpr*>(expr);
            switch (l->litKind) {
                case LiteralExpr::LitKind::Int: {
                    // int: one type only, signed 64-bit; anything larger is an error (no silent wrap).
                    const std::string& v = l->value;
                    unsigned long long n = 0;
                    int base = 10;
                    // Decimal → signed int64 max. Hex/bin/oct → full unsigned 64-bit pattern.
                    const unsigned long long maxDec = 9223372036854775807ULL; // INT64_MAX
                    const unsigned long long maxHex = 18446744073709551615ULL; // UINT64_MAX
                    bool tooBig = !parseIntLiteral(v, n, base) ||
                                  n > (base == 10 ? maxDec : maxHex);
                    if (tooBig) error(l->location, "Integer literal '" + v + "' is out of range for int (max " +
                                      (base == 10 ? "9223372036854775807" : "0xFFFFFFFFFFFFFFFF") + ")");
                    return makeBuiltin(TypeKind::Int);
                }
                case LiteralExpr::LitKind::Double: return makeBuiltin(TypeKind::Double);
                case LiteralExpr::LitKind::Bool:   return makeBuiltin(TypeKind::Bool);
                case LiteralExpr::LitKind::String: return makeBuiltin(TypeKind::String);
                case LiteralExpr::LitKind::Null:   return makeBuiltin(TypeKind::Null);
            }
            break;
        }
        case ExprKind::Ident: {
            auto* id = static_cast<const IdentExpr*>(expr);
            Symbol* s = symbols_.resolve(id->name);
            if (s) return s->type;
            Symbol* t = symbols_.resolveType(id->name);
            if (t) return t->type;
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::This: {
            if (currentClass_) return Type(TypeKind::Class, currentClass_->name);
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::Binary: {
            auto* b = static_cast<const BinaryExpr*>(expr);
            Type lt = typeOf(b->left.get());
            // comparisons → bool
            if (b->op == TokenType::EqEq || b->op == TokenType::NotEq ||
                b->op == TokenType::Lt || b->op == TokenType::Le ||
                b->op == TokenType::Gt || b->op == TokenType::Ge ||
                b->op == TokenType::AndAnd || b->op == TokenType::OrOr) {
                return makeBuiltin(TypeKind::Bool);
            }
            Type rt = typeOf(b->right.get());
            if (b->op == TokenType::Plus && (lt.kind == TypeKind::String || rt.kind == TypeKind::String))
                return makeBuiltin(TypeKind::String);                    // "a" + 1  /  1 + "a"
            // element-wise array op: int[]/double[] ±*/ scalar  → same array type
            auto isNumericArr = [](const Type& t) {
                return t.kind == TypeKind::Array && t.element &&
                       (t.element->kind == TypeKind::Int || t.element->kind == TypeKind::Double);
            };
            if ((b->op == TokenType::Plus || b->op == TokenType::Minus || b->op == TokenType::Star ||
                 b->op == TokenType::Slash || b->op == TokenType::Percent) &&
                ((isNumericArr(lt) && isNumeric(rt)) || (isNumericArr(rt) && isNumeric(lt)))) {
                return isNumericArr(lt) ? lt : rt;
            }
            if (isNumeric(lt) && isNumeric(rt))
                return makeBuiltin(lt.kind == TypeKind::Double || rt.kind == TypeKind::Double
                                   ? TypeKind::Double : TypeKind::Int);  // 1 + 2.5 is a double
            if (lt.kind == TypeKind::Unknown || rt.kind == TypeKind::Unknown) {
                // one side unknown: only claim a type when the known side already decides it
                if (lt.kind == TypeKind::Double || rt.kind == TypeKind::Double) return makeBuiltin(TypeKind::Double);
                return makeBuiltin(TypeKind::Unknown);
            }
            return lt;
        }
        case ExprKind::Unary: {
            auto* u = static_cast<const UnaryExpr*>(expr);
            if (u->op == TokenType::Not) return makeBuiltin(TypeKind::Bool);
            return typeOf(u->operand.get());
        }
        case ExprKind::Assign:
            return typeOf(static_cast<const AssignExpr*>(expr)->value.get());
        case ExprKind::Call: {
            {
                auto* call = static_cast<const CallExpr*>(expr);
                if (call->callee->kind == ExprKind::Member) {
                    auto* mem = static_cast<const MemberExpr*>(call->callee.get());
                    if (mem->member == "__fill" && mem->object->kind == ExprKind::Construct)
                        return typeOf(mem->object.get());
                    if (mem->member == "filter") {   // list.filter(...) keeps the list type
                        const Type ot = typeOf(mem->object.get());
                        if (ot.name == "List" && ot.typeArgs.size() == 1) return ot;
                    }
                }
            }
            auto* c = static_cast<const CallExpr*>(expr);
            if (c->callee->kind == ExprKind::Ident) {
                const std::string& cname = static_cast<const IdentExpr*>(c->callee.get())->name;
                std::vector<Symbol*> candidates;
                symbols_.resolveAll(cname, candidates);
                candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                    [](Symbol* s){ return !s || s->kind != SymbolKind::Function; }), candidates.end());
                if (!candidates.empty()) {
                    Symbol* best = resolveOverload(cname, c->args, candidates);
                    if (!best) best = candidates[0];
                    if (best->declNode && best->declNode->kind == DeclKind::Function) {
                        auto* fn = static_cast<const FunctionDecl*>(best->declNode);
                        if (!fn->typeParams.empty()) return inferGenericCallType(fn, c);
                    }
                    return best->returnType;
                }
            } else if (c->callee->kind == ExprKind::Member) {
                auto* m = static_cast<const MemberExpr*>(c->callee.get());
                Type ot = typeOf(m->object.get());
                if (ot.kind == TypeKind::Array) {
                    if (m->member == "append" || m->member == "add" ||
                        m->member == "remove" || m->member == "removeAt") return makeBuiltin(TypeKind::Void);
                    if (m->member == "length") return makeBuiltin(TypeKind::Int);
                    if (m->member == "isEmpty") return makeBuiltin(TypeKind::Bool);
                    if (m->member == "filter") return ot;
                    if (m->member == "map" && c->args.size() == 1 && c->args[0]->kind == ExprKind::Lambda) {
                        Type mapped(TypeKind::Array);
                        mapped.element = std::make_shared<Type>(static_cast<const LambdaExpr*>(c->args[0].get())->resultType);
                        return mapped;
                    }
                    if (m->member == "insert" || m->member == "reverse" || m->member == "sort")
                        return makeBuiltin(TypeKind::Void);
                    if ((m->member == "max" || m->member == "min" || m->member == "sum") && ot.element)
                        return *ot.element;
                    return makeBuiltin(TypeKind::Unknown);
                }
                if (ot.name == "Future" && ot.kind == TypeKind::Generic && !ot.typeArgs.empty()) {   // nz.system Future<T>
                    Symbol* fs = symbols_.resolveType("Future");
                    if (fs && !fs->declNode) {
                        if (m->member == "get") return ot.typeArgs[0];
                        if (m->member == "isDone") return makeBuiltin(TypeKind::Bool);
                        return makeBuiltin(TypeKind::Void);
                    }
                }
                if (ot.name == "ThreadPool" && ot.kind == TypeKind::Class) {
                    Symbol* pool = symbols_.resolveType("ThreadPool");
                    if (pool && !pool->declNode) {
                        if (m->member == "size") return makeBuiltin(TypeKind::Int);
                        return makeBuiltin(TypeKind::Void);
                    }
                }
                if (ot.kind == TypeKind::String && c->args.empty() &&
                    (m->member == "getMessage" || m->member == "getName"))      // catch variable of an exception
                    return makeBuiltin(TypeKind::String);
                if (ot.kind == TypeKind::String) {
                    if (m->member == "left" || m->member == "right" || m->member == "reverse" ||
                        m->member == "toString" || m->member == "substring" || m->member == "toLowerCase" ||
                        m->member == "toUpperCase" || m->member == "trim" || m->member == "replace" ||
                        m->member == "replaceAll" || m->member == "padLeft" || m->member == "padRight" ||
                        m->member == "repeat")
                        return makeBuiltin(TypeKind::String);
                    if (m->member == "length" || m->member == "indexOf" || m->member == "lastIndexOf")
                        return makeBuiltin(TypeKind::Int);
                    if (m->member == "startsWith" || m->member == "endsWith" || m->member == "contains" ||
                        m->member == "isEmpty")
                        return makeBuiltin(TypeKind::Bool);
                    if (m->member == "split") {
                        Type t(TypeKind::Array);
                        t.element = std::make_shared<Type>(TypeKind::String);
                        return t;
                    }
                    if (m->member == "parseInt") return makeBuiltin(TypeKind::Int);
                    if (m->member == "parseDouble") return makeBuiltin(TypeKind::Double);
                    if (m->member == "parseBool") return makeBuiltin(TypeKind::Bool);
                    if (m->member == "toChar") {
                        Type t(TypeKind::Array);
                        t.element = std::make_shared<Type>(TypeKind::String);
                        return t;
                    }
                }
                if (ot.kind == TypeKind::Int && m->member == "toString")
                    return makeBuiltin(TypeKind::String);
                if (ot.kind == TypeKind::Double) {
                    if (m->member == "toString") return makeBuiltin(TypeKind::String);
                    if (m->member == "toInteger") return makeBuiltin(TypeKind::Int);
                }
                if (ot.kind == TypeKind::Bool && m->member == "toString")
                    return makeBuiltin(TypeKind::String);
                if ((ot.kind == TypeKind::Class || ot.kind == TypeKind::Struct) && !ot.name.empty()) {
                    MemberInfo mi;
                    lookupMember(ot.name, m->member, mi);
                    // only when every overload with this argument count agrees on the return type
                    Type rt; bool have = false, conflict = false;
                    for (FunctionDecl* fn : mi.methods) {
                        size_t minA = 0;
                        for (size_t i = 0; i < fn->params.size(); ++i) if (!fn->params[i].defaultValue) minA = i + 1;
                        if (c->args.size() < minA || c->args.size() > fn->params.size()) continue;
                        if (!have) { rt = fn->returnType; have = true; }
                        else if (typeToString(rt) != typeToString(fn->returnType)) conflict = true;
                    }
                    if (have && !conflict && !mi.unknown) return rt;
                }
                // generic class (List<int>, ...): only return types that do not depend on T, e.g. size()
                if (ot.kind == TypeKind::Generic && !ot.name.empty()) {
                    MemberInfo mi;
                    lookupMember(ot.name, m->member, mi);
                    if (!mi.unknown && mi.methods.size() == 1) {
                        const Type& rt = mi.methods.front()->returnType;
                        if (rt.kind == TypeKind::Int || rt.kind == TypeKind::Bool) return rt;
                    }
                }
            }
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::Member: {
            auto* m = static_cast<const MemberExpr*>(expr);
            if (m->object->kind == ExprKind::Ident) {
                const std::string& typeName = static_cast<const IdentExpr*>(m->object.get())->name;
                if (!symbols_.resolve(typeName) && typeName == "System") {
                    if (m->member == "version" || m->member == "username" ||
                        m->member == "userhome" || m->member == "userdir")
                        return makeBuiltin(TypeKind::String);
                }
                if (!symbols_.resolve(typeName) && typeName == "Platform") {
                    if (m->member == "operatingSystem" || m->member == "operatingSystemVersion")
                        return makeBuiltin(TypeKind::String);
                    if (m->member == "isWindows" || m->member == "isLinux" || m->member == "isMacOS")
                        return makeBuiltin(TypeKind::Bool);
                }
            }
            // enum TypeName.Variant → the enum type
            if (m->object->kind == ExprKind::Ident) {
                const std::string& typeName = static_cast<const IdentExpr*>(m->object.get())->name;
                Symbol* ts = symbols_.resolveType(typeName);
                if (ts && ts->kind == SymbolKind::Enum && ts->declNode) {
                    auto* en = static_cast<const EnumDecl*>(ts->declNode);
                    for (const auto& v : en->variants) {
                        if (v == m->member) return Type(TypeKind::Enum, typeName);
                    }
                }
            }
            Type ot = typeOf(m->object.get());
            if (ot.kind == TypeKind::Array) {
                if (m->member == "length") return makeBuiltin(TypeKind::Int);
                if (m->member == "isEmpty") return makeBuiltin(TypeKind::Bool);
            }
            if ((ot.kind == TypeKind::Class || ot.kind == TypeKind::Struct) && !ot.name.empty()) {
                MemberInfo mi;
                lookupMember(ot.name, m->member, mi);
                if (mi.found && mi.methods.empty() && !mi.unknown) return mi.type;     // a field
            }
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::Index: {
            auto* i = static_cast<const IndexExpr*>(expr);
            Type ot = typeOf(i->object.get());
            if (ot.kind == TypeKind::Array && ot.element) return *ot.element;
            if (isMapType(ot)) return ot.typeArgs[1];
            if (ot.kind == TypeKind::String) return makeBuiltin(TypeKind::String);
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::Construct: {
            auto* n = static_cast<const ConstructExpr*>(expr);
            if (!n->typeArgs.empty()) {                      // Future<int>(...) keeps its type argument
                Type g(TypeKind::Generic, n->typeName);
                g.typeArgs = n->typeArgs;
                return g;
            }
            // Prefer Struct when the type is declared as a struct.
            Symbol* t = const_cast<SemanticAnalyzer*>(this)->symbols_.resolveType(n->typeName);
            if (t && t->kind == SymbolKind::Struct)
                return Type(TypeKind::Struct, n->typeName);
            return Type(TypeKind::Class, n->typeName);
        }
        case ExprKind::Ternary: {
            auto* t = static_cast<const TernaryExpr*>(expr);
            Type a = typeOf(t->thenExpr.get());
            Type b = typeOf(t->elseExpr.get());
            if (a.kind == TypeKind::Null) return b;
            if (isNumeric(a) && isNumeric(b) && a.kind != b.kind) return makeBuiltin(TypeKind::Double);
            return a;
        }
        case ExprKind::ArrayLiteral: {
            auto* al = static_cast<const ArrayLiteralExpr*>(expr);
            Type t(TypeKind::Array);
            Type elem(TypeKind::Unknown);
            for (auto& e : al->elements) {
                Type et = typeOf(e.get());
                if (et.kind == TypeKind::Array) {                  // [[1, 2], [3]] : array of arrays
                    if (elem.kind == TypeKind::Unknown) elem = et;
                    continue;
                }
                if (!isKnownPrimitive(et)) { elem = Type(TypeKind::Unknown); break; }
                if (elem.kind == TypeKind::Unknown) elem = et;
                else if (elem.kind != et.kind) {
                    if (isNumeric(elem) && isNumeric(et)) elem = Type(TypeKind::Double);
                    else { elem = Type(TypeKind::Unknown); break; }          // mixed: reported elsewhere
                }
            }
            t.element = std::make_shared<Type>(elem);
            return t;
        }
        case ExprKind::MapLiteral:
            return Type(TypeKind::Map);
        default:
            break;
    }
    return makeBuiltin(TypeKind::Unknown);
}

void SemanticAnalyzer::checkThisUsage(const Token& loc) {
    if (!currentClass_) {
        error(loc, "'this' can only be used inside a class method or constructor");
        return;
    }
    if (inStaticContext_) {
        error(loc, "'this' cannot be used in a static context");
    }
}

// `Map<K,V> m = {k: v, ...};`  becomes  `Map<K,V>().putInit(k, v)...` (class Map of nz.collections.map).
void SemanticAnalyzer::lowerMapLiteral(const Type& t, ExprPtr& init) {
    if (!init || init->kind != ExprKind::MapLiteral || !isMapType(t)) return;
    auto* lit = static_cast<MapLiteralExpr*>(init.get());
    const Token at = lit->location;
    auto ctor = std::make_unique<ConstructExpr>(at, "Map", std::vector<ExprPtr>{});
    ctor->typeArgs = t.typeArgs;
    ExprPtr chain = std::move(ctor);
    std::unordered_set<std::string> seen;
    for (auto& [k, v] : lit->entries) {
        lowerMapLiteral(t.typeArgs[1], v);                 // nested map literal
        if (k->kind == ExprKind::Literal) {
            const std::string& key = static_cast<LiteralExpr*>(k.get())->value;
            if (!seen.insert(key).second) error(k->location, "Duplicate key " + key + " in map literal");
        }
        const Expr* parts[] = {k.get(), v.get()};
        for (int p = 0; p < 2; ++p) {
            Type pt = typeOf(parts[p]);
            if (!isAssignable(t.typeArgs[p], pt))
                error(parts[p]->location, std::string(p == 0 ? "Map key" : "Map value") + " must be " +
                                          typeToString(t.typeArgs[p]) + ", got " + typeToString(pt));
        }
        std::vector<ExprPtr> args;
        args.push_back(std::move(k));
        args.push_back(std::move(v));
        auto member = std::make_unique<MemberExpr>(at, std::move(chain), "putInit");
        chain = std::make_unique<CallExpr>(at, std::move(member), std::move(args));
    }
    init = std::move(chain);
}

void SemanticAnalyzer::checkConstAssignment(const Expr* target, const Token& loc) {
    if (!target) return;
    if (target->kind == ExprKind::Ident) {
        auto* id = static_cast<const IdentExpr*>(target);
        Symbol* s = symbols_.resolve(id->name);
        if (s && s->isConst) {
            error(loc, "Cannot assign to const variable '" + id->name + "'");
        }
    }
    if (target->kind == ExprKind::Member) {          // FileMode.Write = ...
        auto* m = static_cast<const MemberExpr*>(target);
        if (m->object->kind != ExprKind::Ident) return;
        Symbol* t = symbols_.resolveType(static_cast<const IdentExpr*>(m->object.get())->name);
        if (!t || t->kind != SymbolKind::Class || !t->declNode) return;
        for (auto& d : static_cast<ClassDecl*>(t->declNode)->members) {
            if (d->kind != DeclKind::Field) continue;
            auto* f = static_cast<FieldDecl*>(d.get());
            if (f->name == m->member && f->isConst) error(loc, "Cannot assign to const field '" + f->name + "'");
        }
    }
}

void SemanticAnalyzer::ensureInitialized(Symbol* sym, const Token& loc) {
    if (!sym) return;
    // Language rule: an uninitialized global / static / field gets 0, 0.0, false or "" and an uninitialized
    // local int / double / bool keeps an unspecified (garbage) value, so no "uninitialized" error is raised.
    (void)loc;
}

Symbol* SemanticAnalyzer::resolveOverload(const std::string& name,
                                          const std::vector<ExprPtr>& args,
                                          const std::vector<Symbol*>& candidates) {
    if (candidates.empty()) return nullptr;

    struct Scored {
        Symbol* sym;
        int score;
        int exact;
    };
    std::vector<Scored> viable;

    for (Symbol* cand : candidates) {
        if (!cand) continue;
        const auto& params = cand->params;
        size_t minArgs = 0;
        for (const auto& p : params) if (!p.defaultValue) ++minArgs;
        if (args.size() < minArgs || args.size() > params.size()) continue;

        int score = 0;
        int exact = 0;
        bool ok = true;
        for (size_t i = 0; i < args.size(); ++i) {
            Type at = typeOf(args[i].get());
            const Type& pt = params[i].type;
            // Type parameters (T, K, ...) accept any argument; concrete type is inferred later.
            if (pt.kind == TypeKind::TypeParam || at.kind == TypeKind::TypeParam) {
                score += 3;
                continue;
            }
            if (at.kind == TypeKind::Unknown || pt.kind == TypeKind::Unknown) {
                score += 1;
                continue;
            }
            if (typeToString(at) == typeToString(pt)) {
                score += 10;
                ++exact;
            } else if (isNumeric(at) && isNumeric(pt)) {
                if (at.kind == TypeKind::Int && pt.kind == TypeKind::Double) score += 6;
                else if (at.kind == TypeKind::Double && pt.kind == TypeKind::Int) score += 2;
                else score += 4;
            } else if (isAssignable(pt, at)) {
                score += 5;
            } else {
                ok = false;
                break;
            }
        }
        if (ok) viable.push_back({cand, score * 100 + exact * 10 - (int)params.size(), exact});
    }

    if (viable.empty()) return nullptr;
    std::sort(viable.begin(), viable.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.exact > b.exact;
    });
    return viable[0].sym;
}


} // namespace nz
