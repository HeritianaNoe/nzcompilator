#pragma once
#include <string>
#include <string_view>

namespace nz {

enum class TokenType {
    // Keywords
    KwInt, KwBool, KwDouble, KwString, KwVoid, KwConst,
    KwClass, KwExtends, KwInterface, KwAbstract, KwImplements, KwOverride,
    KwStatic, KwStruct, KwEnum, KwIf, KwElse, KwSwitch, KwCase, KwFor, KwWhile, KwDo,
    KwBreak, KwContinue,
    KwTry, KwCatch, KwFinally, KwThrow,
    KwReturn, KwImport, KwPackage, KwThis, KwTrue, KwFalse, KwNull,
    KwPublic, KwPrivate, KwProtected,

    // Literals
    IntLiteral, DoubleLiteral, StringLiteral, RawStringLiteral, Ident,

    // Operators & punctuation
    Plus, Minus, Star, Slash, Percent,  // + - * / %
    PlusEq, MinusEq, StarEq, SlashEq, PercentEq, // += -= *= /= %=
    BitOrEq, BitAndEq, BitXorEq, ShlEq, ShrEq, // |= &= ^= <<= >>=
    PlusPlus, MinusMinus,               // ++ --
    FatArrow,                           // =>
    BitOr, BitAnd, BitXor, BitNot,      // | & ^ ~
    Shl, Shr,                           // << >>
    OrOr, AndAnd, Not,                  // || && !
    EqEq, NotEq,                        // == !=
    Lt, Le, Gt, Ge,                     // < <= > >=
    Assign,                             // =
    Question, Colon,                    // ? :

    LParen, RParen, LBrace, RBrace, LBracket, RBracket,
    Semicolon, Comma, Dot,

    // Special
    Eof, Error
};

struct Token {
    TokenType type = TokenType::Eof;
    std::string lexeme;
    int line = 1;
    int column = 1;

    // For string literals that contain interpolations we keep the raw content.
    // The parser will later split "{expr}" parts.
    bool hasInterpolation = false;

    // Id of the source file this token comes from (see Diagnostics.hpp); 0 = unknown.
    int file = 0;

    Token() = default;
    Token(TokenType t, std::string_view lex, int l, int c, bool interp = false)
        : type(t), lexeme(lex), line(l), column(c), hasInterpolation(interp) {}
};

std::string_view tokenTypeName(TokenType t);

} // namespace nz
