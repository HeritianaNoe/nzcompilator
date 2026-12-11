#include "Lexer.hpp"
#include <iostream>
#include <cassert>
#include <vector>
#include <string>

using namespace nz;

void printToken(const Token& t) {
    std::cout << tokenTypeName(t.type) << "  \"" << t.lexeme << "\""
              << "  (line " << t.line << ":" << t.column << ")";
    if (t.hasInterpolation) std::cout << "  [interp]";
    std::cout << "\n";
}

int main() {
    const char* source = R"(
// Comment line
/* multi
   line */
import "std.nz";

class Personne {
    string nom;
    int age = 20;

    Personne(string n, int a = 20) {
        this.nom = n;
        this.age = a;
    }

    string getNom() => nom;
    void setNom(string n) => nom = n;
}

void main() {
    Personne p = Personne("Rakoto", 25);
    write("Nom: {p.nom}, Age: {p.age}");
    int[] t;
    t = [];
    t.push(10);
    if (t.length > 0) {
        write("ok");
    }
}
)";

    Lexer lexer(source);
    std::vector<Token> tokens;

    std::cout << "=== Token stream ===\n";
    while (true) {
        Token t = lexer.nextToken();
        tokens.push_back(t);
        printToken(t);
        if (t.type == TokenType::Eof || t.type == TokenType::Error) break;
    }

    // Quick assertions
    assert(!tokens.empty());
    assert(tokens.back().type == TokenType::Eof);

    // First real token should be import
    bool foundImport = false;
    for (const auto& t : tokens) {
        if (t.type == TokenType::KwImport) {
            foundImport = true;
            break;
        }
    }
    assert(foundImport && "Expected 'import' keyword");

    // String literal "std.nz"
    bool foundStd = false;
    for (const auto& t : tokens) {
        if (t.type == TokenType::StringLiteral && t.lexeme == "std.nz") {
            foundStd = true;
            break;
        }
    }
    assert(foundStd && "Expected string literal \"std.nz\"");

    // class keyword
    bool foundClass = false;
    for (const auto& t : tokens) {
        if (t.type == TokenType::KwClass) {
            foundClass = true;
            break;
        }
    }
    assert(foundClass && "Expected 'class' keyword");

    // Arrow =>
    bool foundArrow = false;
    for (const auto& t : tokens) {
        if (t.type == TokenType::Arrow) {
            foundArrow = true;
            break;
        }
    }
    assert(foundArrow && "Expected '=>' token");

    // String with interpolation
    bool foundInterp = false;
    for (const auto& t : tokens) {
        if (t.type == TokenType::StringLiteral && t.hasInterpolation) {
            foundInterp = true;
            break;
        }
    }
    assert(foundInterp && "Expected interpolated string");

    // Identifiers
    bool foundPersonne = false;
    for (const auto& t : tokens) {
        if (t.type == TokenType::Ident && t.lexeme == "Personne") {
            foundPersonne = true;
            break;
        }
    }
    assert(foundPersonne && "Expected identifier Personne");

    // Strings: "..." and '...' are both string literals (content without the quotes)
    {
        Lexer lx2("\"abc\" 'def' '' \"\"");
        Token t1 = lx2.nextToken(), t2 = lx2.nextToken(), t3 = lx2.nextToken(), t4 = lx2.nextToken();
        assert(t1.type == TokenType::StringLiteral && t1.lexeme == "abc");
        assert(t2.type == TokenType::StringLiteral && t2.lexeme == "def");
        assert(t3.type == TokenType::StringLiteral && t3.lexeme.empty());
        assert(t4.type == TokenType::StringLiteral && t4.lexeme.empty());
    }

    // `new` is not a keyword any more
    {
        Lexer lx3("new");
        assert(lx3.nextToken().type == TokenType::Ident);
    }


    // Regression: token locations refer to the token start, including multiline input.
    {
        Lexer lx("\n\n  int value;\n  \"first\\nsecond\"");
        Token kw = lx.nextToken();
        Token id = lx.nextToken();
        Token semi = lx.nextToken();
        Token str = lx.nextToken();
        assert(kw.line == 3 && kw.column == 3);
        assert(id.line == 3 && id.column == 7);
        assert(semi.line == 3 && semi.column == 12);
        assert(str.line == 4 && str.column == 3);
    }

    // Regression: malformed exponents and unterminated block comments are errors.
    {
        Lexer lx("12e 4.2e+");
        assert(lx.nextToken().type == TokenType::Error);
        assert(lx.nextToken().type == TokenType::Error);
    }
    {
        Lexer lx("/* never closed");
        Token bad = lx.nextToken();
        assert(bad.type == TokenType::Error);
        assert(bad.lexeme == "Unterminated block comment");
        assert(bad.line == 1 && bad.column == 1);
    }

    std::cout << "\n✅ All lexer unit tests passed (" << tokens.size() << " tokens).\n";
    return 0;
}
