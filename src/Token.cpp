#include "Token.hpp"

namespace nz {

std::string_view tokenTypeName(TokenType t) {
    switch (t) {
        case TokenType::KwInt:         return "int";
        case TokenType::KwBool:        return "bool";
        case TokenType::KwDouble:      return "double";
        case TokenType::KwString:      return "string";
        case TokenType::KwVoid:        return "void";
        case TokenType::KwConst:       return "const";
        case TokenType::KwClass:       return "class";
        case TokenType::KwExtends:     return "extends";
        case TokenType::KwInterface:   return "interface";
        case TokenType::KwAbstract:    return "abstract";
        case TokenType::KwImplements:  return "implements";
        case TokenType::KwOverride:    return "override";
        case TokenType::KwStatic:      return "static";
        case TokenType::KwStruct:      return "struct";
        case TokenType::KwEnum:        return "enum";
        case TokenType::KwIf:          return "if";
        case TokenType::KwElse:        return "else";
        case TokenType::KwSwitch:      return "switch";
        case TokenType::KwCase:        return "case";
        case TokenType::KwFor:         return "for";
        case TokenType::KwWhile:       return "while";
        case TokenType::KwDo:          return "do";
        case TokenType::KwBreak:       return "break";
        case TokenType::KwContinue:    return "continue";
        case TokenType::KwTry:         return "try";
        case TokenType::KwCatch:       return "catch";
        case TokenType::KwFinally:     return "finally";
        case TokenType::KwThrow:       return "throw";
        case TokenType::KwReturn:      return "return";
        case TokenType::KwImport:      return "import";
        case TokenType::KwPackage:     return "package";
        case TokenType::KwPublic:      return "public";
        case TokenType::KwPrivate:     return "private";
        case TokenType::KwProtected:   return "protected";
        case TokenType::KwThis:        return "this";
        case TokenType::KwTrue:        return "true";
        case TokenType::KwFalse:       return "false";
        case TokenType::KwNull:        return "null";

        case TokenType::IntLiteral:    return "IntLiteral";
        case TokenType::DoubleLiteral: return "DoubleLiteral";
        case TokenType::StringLiteral: return "StringLiteral";
        case TokenType::RawStringLiteral: return "RawStringLiteral";
        case TokenType::Ident:         return "Ident";

        case TokenType::FatArrow:      return "=>";
        case TokenType::Plus:          return "+";
        case TokenType::Minus:         return "-";
        case TokenType::Star:          return "*";
        case TokenType::Slash:         return "/";
        case TokenType::Percent:       return "%";
        case TokenType::PlusEq:        return "+=";
        case TokenType::MinusEq:       return "-=";
        case TokenType::StarEq:        return "*=";
        case TokenType::SlashEq:       return "/=";
        case TokenType::PercentEq:     return "%=";
        case TokenType::BitOrEq:       return "|=";
        case TokenType::BitAndEq:      return "&=";
        case TokenType::BitXorEq:      return "^=";
        case TokenType::ShlEq:         return "<<=";
        case TokenType::ShrEq:         return ">>=";
        case TokenType::PlusPlus:      return "++";
        case TokenType::MinusMinus:    return "--";
        case TokenType::BitOr:         return "|";
        case TokenType::BitAnd:        return "&";
        case TokenType::BitXor:        return "^";
        case TokenType::BitNot:        return "~";
        case TokenType::Shl:           return "<<";
        case TokenType::Shr:           return ">>";
        case TokenType::OrOr:          return "||";
        case TokenType::AndAnd:        return "&&";
        case TokenType::Not:           return "!";
        case TokenType::EqEq:          return "==";
        case TokenType::NotEq:         return "!=";
        case TokenType::Lt:            return "<";
        case TokenType::Le:            return "<=";
        case TokenType::Gt:            return ">";
        case TokenType::Ge:            return ">=";
        case TokenType::Assign:        return "=";
        case TokenType::Question:      return "?";
        case TokenType::Colon:         return ":";

        case TokenType::LParen:        return "(";
        case TokenType::RParen:        return ")";
        case TokenType::LBrace:        return "{";
        case TokenType::RBrace:        return "}";
        case TokenType::LBracket:      return "[";
        case TokenType::RBracket:      return "]";
        case TokenType::Semicolon:     return ";";
        case TokenType::Comma:         return ",";
        case TokenType::Dot:           return ".";

        case TokenType::Eof:           return "EOF";
        case TokenType::Error:         return "Error";
    }
    return "???";
}

} // namespace nz
