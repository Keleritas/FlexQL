#pragma once

#include <string>
#include <vector>
#include <cstdint>

// ── Column data types ─────────────────────────────────────────────────────────
enum class ColType { INT, DECIMAL, VARCHAR, TEXT, DATETIME };

inline const char* colTypeName(ColType t) {
    switch (t) {
        case ColType::INT:      return "INT";
        case ColType::DECIMAL:  return "DECIMAL";
        case ColType::VARCHAR:  return "VARCHAR";
        case ColType::TEXT:     return "TEXT";
        case ColType::DATETIME: return "DATETIME";
    }
    return "UNKNOWN";
}

// ── Column definition (used in CREATE TABLE) ──────────────────────────────────
struct ColDef {
    std::string name;
    ColType     type       = ColType::TEXT;
    bool        not_null   = false;
    bool        primary_key = false;
};

// ── Literal value ─────────────────────────────────────────────────────────────
struct Value {
    std::string str;
    bool        is_null = false;
};

// ── WHERE clause (single condition only, per spec) ────────────────────────────
struct WhereClause {
    std::string column;
    std::string op;      // "=", "<", ">", "<=", ">="
    Value       value;
    bool        present = false;
};

// ── INNER JOIN clause ─────────────────────────────────────────────────────────
struct JoinClause {
    std::string table;
    std::string left_col;
    std::string right_col;
    bool        present = false;
};

// ── Statement kinds ───────────────────────────────────────────────────────────
enum class StmtKind { CREATE_TABLE, INSERT, SELECT, UNKNOWN };

struct CreateStmt {
    std::string          table;
    std::vector<ColDef>  cols;
};

struct InsertStmt {
    std::string        table;
    std::vector<Value> values;
    int64_t            expires_at = 0;   // 0 = never
};

struct SelectStmt {
    std::string              table;
    std::vector<std::string> columns;   // empty = SELECT *
    WhereClause              where;
    JoinClause               join;
};

struct Statement {
    StmtKind kind = StmtKind::UNKNOWN;
    CreateStmt create;
    InsertStmt insert;
    SelectStmt select;
};