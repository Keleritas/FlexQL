#pragma once

#include "ast.h"
#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <unordered_map>
#include <cstdint>

// ── One cell ──────────────────────────────────────────────────────────────────
struct Cell {
    std::string value;
    bool        is_null = false;
};

// ── One row ───────────────────────────────────────────────────────────────────
struct Row {
    std::vector<Cell> cells;
    int64_t           expires_at = 0;   // unix epoch seconds; 0 = never
    bool              deleted    = false;
};

// ── Table ─────────────────────────────────────────────────────────────────────
struct Table {
    std::string          name;
    std::vector<ColDef>  schema;
    int                  pk_col = -1;   // index of PK column, -1 if none
    std::vector<Row>     rows;

    // Primary-key index: pk_value → row index
    std::unordered_map<std::string, size_t> pk_index;

    int colIndex(const std::string& col_name) const;
};

// ── Result row callback ───────────────────────────────────────────────────────
// Return false to abort iteration
using RowCallback = std::function<bool(
    int                           col_count,
    const std::vector<const char*>& values,
    const std::vector<const char*>& col_names
)>;

// ── Database ──────────────────────────────────────────────────────────────────
class Database {
public:
    Database()  = default;
    ~Database() = default;

    // DDL
    void createTable(const std::vector<ColDef>& cols,
                     const std::string& name);

    // DML
    void insert(const std::string& table,
                const std::vector<Value>& values,
                int64_t expires_at);

    void select(const std::string& table,
                const std::vector<std::string>& cols,
                const WhereClause& where,
                const JoinClause&  join,
                RowCallback        cb);

    Table* findTable(const std::string& name);

    // Mark expired rows deleted (called by ExpirationManager)
    void sweepExpired();

private:
    std::vector<std::unique_ptr<Table>> tables_;
};