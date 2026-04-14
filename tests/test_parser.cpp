#include "parser.h"
#include "ast.h"
#include <cassert>
#include <iostream>
#include <string>

static int passed = 0, failed = 0;

#define CHECK(cond, msg) \
    do { \
        if (cond) { std::cout << "  PASS: " << (msg) << "\n"; ++passed; } \
        else      { std::cout << "  FAIL: " << (msg) \
                              << "  (line " << __LINE__ << ")\n"; ++failed; } \
    } while(0)

#define CHECK_THROW(expr, msg) \
    do { \
        bool threw = false; \
        try { expr; } catch (const ParseError&) { threw = true; } \
        CHECK(threw, msg); \
    } while(0)

// ── CREATE TABLE ──────────────────────────────────────────────────────────────
static void testCreateTable() {
    std::cout << "\n=== CREATE TABLE ===\n";

    auto s = parseSQL(
        "CREATE TABLE STUDENT (ID INT PRIMARY KEY NOT NULL, NAME TEXT NOT NULL);");
    CHECK(s.kind == StmtKind::CREATE_TABLE,          "kind == CREATE_TABLE");
    CHECK(s.create.table == "STUDENT",               "table name");
    CHECK(s.create.cols.size() == 2,                 "col count == 2");
    CHECK(s.create.cols[0].type == ColType::INT,     "col0 type INT");
    CHECK(s.create.cols[0].primary_key,              "col0 is PK");
    CHECK(s.create.cols[0].not_null,                 "col0 NOT NULL");
    CHECK(s.create.cols[1].type == ColType::TEXT,    "col1 type TEXT");
    CHECK(s.create.cols[1].not_null,                 "col1 NOT NULL");

    // Multiple types
    auto s2 = parseSQL(
        "CREATE TABLE T (A DECIMAL, B VARCHAR(255), C DATETIME);");
    CHECK(s2.create.cols[0].type == ColType::DECIMAL,  "DECIMAL type");
    CHECK(s2.create.cols[1].type == ColType::VARCHAR,  "VARCHAR type");
    CHECK(s2.create.cols[2].type == ColType::DATETIME, "DATETIME type");
}

// ── INSERT ────────────────────────────────────────────────────────────────────
static void testInsert() {
    std::cout << "\n=== INSERT ===\n";

    auto s = parseSQL("INSERT INTO STUDENT VALUES (1, 'Alice');");
    CHECK(s.kind == StmtKind::INSERT,           "kind == INSERT");
    CHECK(s.insert.table == "STUDENT",          "table name");
    CHECK(s.insert.values.size() == 2,          "val count == 2");
    CHECK(s.insert.values[0].str == "1",        "val[0] == 1");
    CHECK(s.insert.values[1].str == "Alice",    "val[1] == Alice");
    CHECK(s.insert.expires_at == 0,             "expires_at == 0");

    // NULL value
    auto s2 = parseSQL("INSERT INTO T VALUES (42, NULL);");
    CHECK(s2.insert.values[1].is_null,          "NULL value parsed");

    // EXPIRES keyword
    auto s3 = parseSQL("INSERT INTO T VALUES (1, EXPIRES 9999999999);");
    CHECK(s3.insert.expires_at == 9999999999LL, "EXPIRES timestamp");
}

// ── SELECT * ─────────────────────────────────────────────────────────────────
static void testSelectStar() {
    std::cout << "\n=== SELECT * ===\n";

    auto s = parseSQL("SELECT * FROM STUDENT;");
    CHECK(s.kind == StmtKind::SELECT,       "kind == SELECT");
    CHECK(s.select.table == "STUDENT",      "table name");
    CHECK(s.select.columns.empty(),         "columns empty = SELECT *");
    CHECK(!s.select.where.present,          "no WHERE");
    CHECK(!s.select.join.present,           "no JOIN");
}

// ── SELECT cols WHERE ─────────────────────────────────────────────────────────
static void testSelectWhere() {
    std::cout << "\n=== SELECT cols WHERE ===\n";

    auto s = parseSQL("SELECT ID, NAME FROM STUDENT WHERE ID = 1;");
    CHECK(s.select.columns.size() == 2,         "col count == 2");
    CHECK(s.select.columns[0] == "ID",          "col[0] == ID");
    CHECK(s.select.columns[1] == "NAME",        "col[1] == NAME");
    CHECK(s.select.where.present,               "WHERE present");
    CHECK(s.select.where.column == "ID",        "WHERE column == ID");
    CHECK(s.select.where.op == "=",             "WHERE op == =");
    CHECK(s.select.where.value.str == "1",      "WHERE value == 1");

    // Comparison operators
    auto s2 = parseSQL("SELECT * FROM T WHERE SCORE >= 90;");
    CHECK(s2.select.where.op == ">=",           "op >= parsed");

    auto s3 = parseSQL("SELECT * FROM T WHERE AGE != 0;");
    CHECK(s3.select.where.op == "!=",           "op != parsed");
}

// ── INNER JOIN ────────────────────────────────────────────────────────────────
static void testInnerJoin() {
    std::cout << "\n=== INNER JOIN ===\n";

    auto s = parseSQL(
        "SELECT * FROM A INNER JOIN B ON A.id = B.a_id;");
    CHECK(s.select.join.present,                 "JOIN present");
    CHECK(s.select.join.table == "B",            "join table == B");
    CHECK(s.select.join.left_col  == "id",       "join left == id");
    CHECK(s.select.join.right_col == "a_id",     "join right == a_id");
    CHECK(!s.select.where.present,               "no WHERE");

    // JOIN + WHERE
    auto s2 = parseSQL(
        "SELECT * FROM A INNER JOIN B ON A.id = B.a_id WHERE A.active = 1;");
    CHECK(s2.select.join.present,                "JOIN present");
    CHECK(s2.select.where.present,               "WHERE present");
    CHECK(s2.select.where.column == "active",    "WHERE column stripped");
}

// ── Error cases ───────────────────────────────────────────────────────────────
static void testErrors() {
    std::cout << "\n=== Error cases ===\n";

    CHECK_THROW(parseSQL("DROP TABLE FOO;"),         "DROP TABLE throws");
    CHECK_THROW(parseSQL("CREATE TABLE;"),           "missing table name throws");
    CHECK_THROW(parseSQL("INSERT INTO T VALUES;"),   "missing ( throws");
    CHECK_THROW(parseSQL("SELECT * WHERE x = 1;"),  "missing FROM throws");
}

// ── main ──────────────────────────────────────────────────────────────────────
int main() {
    std::cout << "FlexQL Parser Tests\n"
              << "===================\n";
    testCreateTable();
    testInsert();
    testSelectStar();
    testSelectWhere();
    testInnerJoin();
    testErrors();
    std::cout << "\nResults: " << passed << " passed, "
              << failed << " failed\n";
    return failed ? 1 : 0;
}