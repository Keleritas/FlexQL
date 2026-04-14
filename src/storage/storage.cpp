#include "storage.h"
#include "expiration.h"
#include <stdexcept>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

// ── Table helpers ─────────────────────────────────────────────────────────────
int Table::colIndex(const std::string& col_name) const {
    for (int i = 0; i < (int)schema.size(); i++) {
        if (strcasecmp(schema[i].name.c_str(), col_name.c_str()) == 0) return i;
    }
    return -1;
}

// ── Value comparison ──────────────────────────────────────────────────────────
namespace {

bool matchValues(const std::string& cell, const std::string& cond,
                 const std::string& op, ColType type) {
    if (op == "=" || op == "==") {
        if (type == ColType::INT || type == ColType::DECIMAL)
            return std::stod(cell) == std::stod(cond);
        return strcasecmp(cell.c_str(), cond.c_str()) == 0;
    }
    double a = std::stod(cell), b = std::stod(cond);
    if (op == "<")  return a <  b;
    if (op == ">")  return a >  b;
    if (op == "<=") return a <= b;
    if (op == ">=") return a >= b;
    if (op == "!=" || op == "<>")
        return strcasecmp(cell.c_str(), cond.c_str()) != 0;
    return false;
}

bool rowExpired(const Row& row) {
    return row.expires_at > 0 && row.expires_at <= nowUnix();
}

bool applyWhere(const Table& tbl, const Row& row, const WhereClause& wh) {
    if (!wh.present) return true;
    int ci = tbl.colIndex(wh.column);
    if (ci < 0) return false;
    if (row.cells[ci].is_null) return false;
    return matchValues(row.cells[ci].value, wh.value.str,
                       wh.op, tbl.schema[ci].type);
}

} // anonymous namespace

// ── Database: DDL ─────────────────────────────────────────────────────────────
void Database::createTable(const std::vector<ColDef>& cols,
                           const std::string& name) {
    for (auto& t : tables_) {
        if (strcasecmp(t->name.c_str(), name.c_str()) == 0)
            throw std::runtime_error("Table already exists: " + name);
    }
    auto tbl     = std::make_unique<Table>();
    tbl->name    = name;
    tbl->schema  = cols;
    tbl->pk_col  = -1;
    for (int i = 0; i < (int)cols.size(); i++) {
        if (cols[i].primary_key) { tbl->pk_col = i; break; }
    }
    tbl->rows.reserve(1024);
    tables_.push_back(std::move(tbl));
}

// ── Database: DML INSERT ──────────────────────────────────────────────────────
void Database::insert(const std::string& table,
                      const std::vector<Value>& values,
                      int64_t expires_at) {
    Table* tbl = findTable(table);
    if (!tbl) throw std::runtime_error("Table not found: " + table);
    if ((int)values.size() != (int)tbl->schema.size())
        throw std::runtime_error(
            "Column count mismatch: expected " +
            std::to_string(tbl->schema.size()) +
            ", got " + std::to_string(values.size()));

    Row row;
    row.expires_at = expires_at;
    row.cells.reserve(values.size());
    for (auto& v : values) {
        Cell c;
        c.value   = v.str;
        c.is_null = v.is_null;
        row.cells.push_back(std::move(c));
    }

    size_t row_idx = tbl->rows.size();
    tbl->rows.push_back(std::move(row));

    // Update PK index
    if (tbl->pk_col >= 0 && !values[tbl->pk_col].is_null) {
        tbl->pk_index[values[tbl->pk_col].str] = row_idx;
    }
}

// ── Database: SELECT ──────────────────────────────────────────────────────────
void Database::select(const std::string& table,
                      const std::vector<std::string>& req_cols,
                      const WhereClause& where,
                      const JoinClause& join,
                      RowCallback cb) {
    Table* tblA = findTable(table);
    if (!tblA) throw std::runtime_error("Table not found: " + table);

    // ── Simple SELECT (no JOIN) ───────────────────────────────────────────────
    if (!join.present) {
        // Build column map
        std::vector<int> col_map;
        if (req_cols.empty()) {
            for (int i = 0; i < (int)tblA->schema.size(); i++) col_map.push_back(i);
        } else {
            for (auto& cn : req_cols) {
                int ci = tblA->colIndex(cn);
                if (ci < 0)
                    throw std::runtime_error("Unknown column: " + cn);
                col_map.push_back(ci);
            }
        }

        // Build output name arrays
        std::vector<const char*> col_names;
        for (int i : col_map) col_names.push_back(tblA->schema[i].name.c_str());

        // PK index fast path for "col = value" WHERE on PK
        size_t start = 0, end = tblA->rows.size();
        if (where.present && where.op == "=" && tblA->pk_col >= 0 &&
            strcasecmp(where.column.c_str(),
                       tblA->schema[tblA->pk_col].name.c_str()) == 0) {
            auto it = tblA->pk_index.find(where.value.str);
            if (it == tblA->pk_index.end()) return; // no hit
            start = it->second;
            end   = start + 1;
        }

        std::vector<const char*> values(col_map.size());
        for (size_t r = start; r < end; r++) {
            const Row& row = tblA->rows[r];
            if (row.deleted || rowExpired(row)) continue;
            if (!applyWhere(*tblA, row, where)) continue;

            for (size_t i = 0; i < col_map.size(); i++) {
                const Cell& c = row.cells[col_map[i]];
                values[i] = c.is_null ? nullptr : c.value.c_str();
            }
            if (!cb((int)col_map.size(), values, col_names)) return;
        }
        return;
    }

    // ── INNER JOIN ────────────────────────────────────────────────────────────
    Table* tblB = findTable(join.table);
    if (!tblB) throw std::runtime_error("Join table not found: " + join.table);

    int la = tblA->colIndex(join.left_col);
    int rb = tblB->colIndex(join.right_col);
    if (la < 0 || rb < 0)
        throw std::runtime_error("Join column not found");

    int total = (int)(tblA->schema.size() + tblB->schema.size());
    std::vector<const char*> col_names(total);
    for (int i = 0; i < (int)tblA->schema.size(); i++)
        col_names[i] = tblA->schema[i].name.c_str();
    for (int i = 0; i < (int)tblB->schema.size(); i++)
        col_names[tblA->schema.size() + i] = tblB->schema[i].name.c_str();

    std::vector<const char*> values(total);

    for (auto& rowA : tblA->rows) {
        if (rowA.deleted || rowExpired(rowA)) continue;
        const std::string& keyA = rowA.cells[la].value;
        if (rowA.cells[la].is_null) continue;

        for (auto& rowB : tblB->rows) {
            if (rowB.deleted || rowExpired(rowB)) continue;
            if (rowB.cells[rb].is_null) continue;
            if (strcasecmp(keyA.c_str(), rowB.cells[rb].value.c_str()) != 0) continue;

            // Apply WHERE on combined row (check A then B)
            if (where.present) {
                bool matched = false;
                int wi = tblA->colIndex(where.column);
                if (wi >= 0) {
                    matched = !rowA.cells[wi].is_null &&
                              matchValues(rowA.cells[wi].value,
                                         where.value.str, where.op,
                                         tblA->schema[wi].type);
                } else {
                    wi = tblB->colIndex(where.column);
                    if (wi >= 0)
                        matched = !rowB.cells[wi].is_null &&
                                  matchValues(rowB.cells[wi].value,
                                              where.value.str, where.op,
                                              tblB->schema[wi].type);
                }
                if (!matched) continue;
            }

            for (int i = 0; i < (int)tblA->schema.size(); i++)
                values[i] = rowA.cells[i].is_null ? nullptr : rowA.cells[i].value.c_str();
            for (int i = 0; i < (int)tblB->schema.size(); i++)
                values[tblA->schema.size()+i] = rowB.cells[i].is_null ? nullptr : rowB.cells[i].value.c_str();

            if (!cb(total, values, col_names)) return;
        }
    }
}

// ── Database: lookup ──────────────────────────────────────────────────────────
Table* Database::findTable(const std::string& name) {
    for (auto& t : tables_) {
        if (strcasecmp(t->name.c_str(), name.c_str()) == 0) return t.get();
    }
    return nullptr;
}

// ── Database: sweepExpired ────────────────────────────────────────────────────
void Database::sweepExpired() {
    int64_t now = nowUnix();
    for (auto& tbl : tables_) {
        for (auto& row : tbl->rows) {
            if (!row.deleted && row.expires_at > 0 && row.expires_at <= now)
                row.deleted = true;
        }
    }
}