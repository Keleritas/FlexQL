#include "parser.h"
#include <cctype>
#include <algorithm>
#include <sstream>

// ── Tokeniser ─────────────────────────────────────────────────────────────────
namespace {

struct Tokeniser {
    const std::string& src;
    size_t pos = 0;

    void skipWS() {
        while (pos < src.size() && std::isspace((unsigned char)src[pos])) ++pos;
    }

    // Peek without consuming
    std::string peek() {
        size_t save = pos;
        auto t = next();
        pos = save;
        return t;
    }

    std::string next() {
        skipWS();
        if (pos >= src.size()) return "";

        char c = src[pos];

        // Quoted string
        if (c == '\'' || c == '"') {
            char q = c; ++pos;
            std::string val;
            while (pos < src.size() && src[pos] != q) {
                if (src[pos] == '\\') ++pos;
                val += src[pos++];
            }
            if (pos < src.size()) ++pos; // closing quote
            return "'" + val + "'";
        }

        // Single-char punctuation
        if (c == '(' || c == ')' || c == ',' || c == ';' || c == '*') {
            ++pos; return std::string(1, c);
        }

        // Multi-char operator
        if (c == '<' || c == '>' || c == '!' || c == '=') {
            std::string op(1, c); ++pos;
            if (pos < src.size() && (src[pos] == '=' || src[pos] == '>'))
                op += src[pos++];
            return op;
        }

        // Identifier / keyword / number
        std::string tok;
        while (pos < src.size()) {
            char ch = src[pos];
            if (std::isalnum((unsigned char)ch) || ch == '_' || ch == '.' || ch == '-')
                tok += ch, ++pos;
            else break;
        }
        return tok;
    }

    std::string expect(const std::string& expected) {
        std::string t = next();
        if (toUpper(t) != toUpper(expected))
            throw ParseError("Expected '" + expected + "', got '" + t + "'");
        return t;
    }

    bool tryConsume(const std::string& kw) {
        size_t save = pos;
        std::string t = next();
        if (toUpper(t) == toUpper(kw)) return true;
        pos = save; return false;
    }

    static std::string toUpper(std::string s) {
        for (auto& c : s) c = (char)std::toupper((unsigned char)c);
        return s;
    }

    bool eof() { skipWS(); return pos >= src.size(); }
};

// ── Helpers ───────────────────────────────────────────────────────────────────

ColType parseColType(const std::string& s) {
    auto u = Tokeniser::toUpper(s);
    if (u == "INT" || u == "INTEGER") return ColType::INT;
    if (u == "DECIMAL" || u == "FLOAT" || u == "DOUBLE") return ColType::DECIMAL;
    if (u == "VARCHAR") return ColType::VARCHAR;
    if (u == "TEXT")    return ColType::TEXT;
    if (u == "DATETIME" || u == "DATE") return ColType::DATETIME;
    throw ParseError("Unknown column type: " + s);
}

Value parseValue(const std::string& tok) {
    Value v;
    if (Tokeniser::toUpper(tok) == "NULL") {
        v.is_null = true;
        v.str = "NULL";
        return v;
    }
    // Unquote
    if (!tok.empty() && tok.front() == '\'') {
        v.str = tok.substr(1, tok.size() - 2);
    } else {
        v.str = tok;
    }
    return v;
}

// ── CREATE TABLE ──────────────────────────────────────────────────────────────
Statement parseCreate(Tokeniser& tz) {
    tz.expect("TABLE");
    Statement stmt;
    stmt.kind = StmtKind::CREATE_TABLE;
    stmt.create.table = tz.next();
    if (stmt.create.table.empty())
        throw ParseError("Expected table name after CREATE TABLE");

    tz.expect("(");
    while (true) {
        auto tok = tz.peek();
        if (tok == ")") { tz.next(); break; }
        if (tok.empty()) throw ParseError("Unexpected end inside column list");

        ColDef col;
        col.name = tz.next();
        col.type = parseColType(tz.next());

        // skip VARCHAR(n)
        if (tz.peek() == "(") {
            tz.next();
            while (tz.next() != ")") {}
        }

        // Constraints
        while (true) {
            auto kw = Tokeniser::toUpper(tz.peek());
            if (kw == "NOT") {
                tz.next(); tz.expect("NULL"); col.not_null = true;
            } else if (kw == "PRIMARY") {
                tz.next(); tz.expect("KEY"); col.primary_key = true;
            } else if (kw == "," || kw == ")") {
                break;
            } else {
                tz.next(); // skip unknown constraint token
            }
        }
        stmt.create.cols.push_back(col);
        if (tz.peek() == ",") tz.next();
    }
    return stmt;
}

// ── INSERT ────────────────────────────────────────────────────────────────────
Statement parseInsert(Tokeniser& tz) {
    tz.expect("INTO");
    Statement stmt;
    stmt.kind = StmtKind::INSERT;
    stmt.insert.table = tz.next();
    tz.expect("VALUES");
    tz.expect("(");

    while (true) {
        auto tok = tz.peek();
        if (tok == ")") { tz.next(); break; }
        if (tok.empty()) throw ParseError("Unexpected end inside VALUES");

        if (Tokeniser::toUpper(tok) == "EXPIRES") {
            tz.next();
            stmt.insert.expires_at = std::stoll(tz.next());
        } else {
            stmt.insert.values.push_back(parseValue(tz.next()));
        }
        if (tz.peek() == ",") tz.next();
    }
    return stmt;
}

// Strip table prefix from "table.col" → "col"
std::string stripPrefix(const std::string& s) {
    auto dot = s.find('.');
    return (dot == std::string::npos) ? s : s.substr(dot + 1);
}

// ── SELECT ────────────────────────────────────────────────────────────────────
Statement parseSelect(Tokeniser& tz) {
    Statement stmt;
    stmt.kind = StmtKind::SELECT;

    // Column list
    if (tz.peek() == "*") {
        tz.next(); // SELECT *
    } else {
        while (Tokeniser::toUpper(tz.peek()) != "FROM") {
            auto col = tz.next();
            if (col.empty()) throw ParseError("Expected FROM");
            stmt.select.columns.push_back(stripPrefix(col));
            if (tz.peek() == ",") tz.next();
        }
    }

    tz.expect("FROM");
    stmt.select.table = tz.next();

    // Optional INNER JOIN
    if (Tokeniser::toUpper(tz.peek()) == "INNER") {
        tz.next(); tz.expect("JOIN");
        stmt.select.join.table = tz.next();
        tz.expect("ON");
        std::string lhs = tz.next(); tz.expect("="); std::string rhs = tz.next();
        stmt.select.join.left_col  = stripPrefix(lhs);
        stmt.select.join.right_col = stripPrefix(rhs);
        stmt.select.join.present   = true;
    }

    // Optional WHERE
    if (Tokeniser::toUpper(tz.peek()) == "WHERE") {
        tz.next();
        stmt.select.where.column  = stripPrefix(tz.next());
        stmt.select.where.op      = tz.next();
        stmt.select.where.value   = parseValue(tz.next());
        stmt.select.where.present = true;
    }

    return stmt;
}

} // anonymous namespace

// ── Public entry point ────────────────────────────────────────────────────────
Statement parseSQL(const std::string& sql) {
    Tokeniser tz{sql, 0};
    auto kw = Tokeniser::toUpper(tz.next());

    if (kw == "CREATE") return parseCreate(tz);
    if (kw == "INSERT") return parseInsert(tz);
    if (kw == "SELECT") return parseSelect(tz);

    throw ParseError("Unknown statement: " + kw);
}