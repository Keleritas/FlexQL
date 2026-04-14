#include "storage.h"
#include "expiration.h"
#include "ast.h"
#include <cassert>
#include <iostream>
#include <vector>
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
        try { expr; } catch (const std::exception&) { threw = true; } \
        CHECK(threw, msg); \
    } while(0)

// ── Helpers ───────────────────────────────────────────────────────────────────
static ColDef makeCol(const std::string& name, ColType type,
                      bool pk = false, bool nn = false) {
    ColDef c;
    c.name = name; c.type = type;
    c.primary_key = pk; c.not_null = nn;
    return c;
}

static Value makeVal(const std::string& s) {
    Value v; v.str = s; v.is_null = false; return v;
}

static Value makeNull() {
    Value v; v.is_null = true; return v;
}

// Simple row counter callback
struct Counter {
    int count = 0;
    std::vector<std::string> first_row;

    RowCallback cb() {
        return [this](int col_count,
                      const std::vector<const char*>& values,
                      const std::vector<const char*>& /*names*/) -> bool {
            ++count;
            if (count == 1) {
                for (int i = 0; i < col_count; i++)
                    first_row.push_back(values[i] ? values[i] : "NULL");
            }
            return true;
        };
    }
};

// ── Tests ─────────────────────────────────────────────────────────────────────
static void testCreateAndInsert() {
    std::cout << "\n=== Create & Insert ===\n";
    Database db;

    db.createTable(
        {makeCol("ID",ColType::INT,true,true),
         makeCol("NAME",ColType::TEXT,false,false)},
        "STUDENT");

    // Duplicate table should throw
    CHECK_THROW(db.createTable(
        {makeCol("ID",ColType::INT)}, "STUDENT"),
        "duplicate table throws");

    // Table found
    CHECK(db.findTable("STUDENT") != nullptr, "table found");
    CHECK(db.findTable("NOPE")    == nullptr, "missing table == nullptr");

    // Insert
    db.insert("STUDENT", {makeVal("1"), makeVal("Alice")}, 0);
    db.insert("STUDENT", {makeVal("2"), makeVal("Bob")},   0);

    Counter c;
    WhereClause wh; JoinClause jn;
    db.select("STUDENT", {}, wh, jn, c.cb());
    CHECK(c.count == 2, "SELECT * returns 2 rows");
}

static void testWhereEquals() {
    std::cout << "\n=== WHERE = (PK index) ===\n";
    Database db;
    db.createTable({makeCol("ID",ColType::INT,true), makeCol("V",ColType::TEXT)}, "T");

    for (int i = 1; i <= 1000; i++)
        db.insert("T", {makeVal(std::to_string(i)), makeVal("v"+std::to_string(i))}, 0);

    WhereClause wh;
    wh.column = "ID"; wh.op = "="; wh.value = makeVal("42"); wh.present = true;
    JoinClause jn;

    Counter c;
    db.select("T", {}, wh, jn, c.cb());
    CHECK(c.count == 1,            "PK lookup returns 1 row");
    CHECK(!c.first_row.empty() &&
          c.first_row[0] == "42", "matched row ID == 42");
}

static void testWhereRange() {
    std::cout << "\n=== WHERE > (non-PK) ===\n";
    Database db;
    db.createTable({makeCol("ID",ColType::INT), makeCol("SCORE",ColType::INT)}, "S");
    for (int i = 1; i <= 10; i++)
        db.insert("S", {makeVal(std::to_string(i)), makeVal(std::to_string(i*10))}, 0);

    WhereClause wh;
    wh.column = "SCORE"; wh.op = ">"; wh.value = makeVal("50"); wh.present = true;
    JoinClause jn;

    Counter c;
    db.select("S", {}, wh, jn, c.cb());
    CHECK(c.count == 5, "WHERE SCORE > 50 returns 5 rows");
}

static void testSelectSpecificCols() {
    std::cout << "\n=== SELECT specific columns ===\n";
    Database db;
    db.createTable({makeCol("ID",ColType::INT), makeCol("A",ColType::TEXT),
                    makeCol("B",ColType::TEXT)}, "T");
    db.insert("T", {makeVal("1"), makeVal("hello"), makeVal("world")}, 0);

    WhereClause wh; JoinClause jn;
    int col_count_seen = 0;
    std::string val_seen;

    db.select("T", {"A"}, wh, jn,
        [&](int cc, const std::vector<const char*>& vals,
            const std::vector<const char*>&) -> bool {
            col_count_seen = cc;
            if (vals[0]) val_seen = vals[0];
            return true;
        });
    CHECK(col_count_seen == 1,    "only 1 column returned");
    CHECK(val_seen == "hello",    "correct column value");
}

static void testInnerJoin() {
    std::cout << "\n=== INNER JOIN ===\n";
    Database db;
    db.createTable({makeCol("ID",ColType::INT), makeCol("NAME",ColType::TEXT)}, "DEPT");
    db.createTable({makeCol("EID",ColType::INT), makeCol("DEPT_ID",ColType::INT),
                    makeCol("ENAME",ColType::TEXT)}, "EMP");

    db.insert("DEPT", {makeVal("10"), makeVal("Engineering")}, 0);
    db.insert("DEPT", {makeVal("20"), makeVal("Marketing")},   0);
    db.insert("EMP",  {makeVal("1"),  makeVal("10"), makeVal("Alice")}, 0);
    db.insert("EMP",  {makeVal("2"),  makeVal("10"), makeVal("Bob")},   0);
    db.insert("EMP",  {makeVal("3"),  makeVal("20"), makeVal("Carol")}, 0);

    JoinClause jn;
    jn.table      = "EMP";
    jn.left_col   = "ID";
    jn.right_col  = "DEPT_ID";
    jn.present    = true;
    WhereClause wh;

    Counter c;
    db.select("DEPT", {}, wh, jn, c.cb());
    CHECK(c.count == 3, "INNER JOIN returns 3 rows");

    // JOIN + WHERE
    WhereClause wh2;
    wh2.column = "DEPT_ID"; wh2.op = "="; wh2.value = makeVal("10"); wh2.present = true;
    Counter c2;
    db.select("DEPT", {}, wh2, jn, c2.cb());
    CHECK(c2.count == 2, "JOIN + WHERE returns 2 rows (dept 10)");
}

static void testExpiration() {
    std::cout << "\n=== Row expiration ===\n";
    Database db;
    db.createTable({makeCol("V",ColType::TEXT)}, "EXP");

    // Live row
    db.insert("EXP", {makeVal("live")}, 0);
    // Already-expired row (timestamp in the past)
    int64_t past = nowUnix() - 10;
    db.insert("EXP", {makeVal("dead")}, past);

    // Sweep
    db.sweepExpired();

    WhereClause wh; JoinClause jn;
    Counter c;
    db.select("EXP", {}, wh, jn, c.cb());
    CHECK(c.count == 1,                          "expired row not returned");
    CHECK(!c.first_row.empty() &&
          c.first_row[0] == "live",              "live row returned");

    // Future expiry should still appear
    int64_t future = nowUnix() + 3600;
    db.insert("EXP", {makeVal("future")}, future);
    Counter c2;
    db.select("EXP", {}, wh, jn, c2.cb());
    CHECK(c2.count == 2, "future-expiry row still visible");
}

static void testNullValues() {
    std::cout << "\n=== NULL values ===\n";
    Database db;
    db.createTable({makeCol("ID",ColType::INT), makeCol("NOTE",ColType::TEXT)}, "N");
    db.insert("N", {makeVal("1"), makeNull()}, 0);

    WhereClause wh; JoinClause jn;
    bool null_seen = false;
    db.select("N", {}, wh, jn,
        [&](int, const std::vector<const char*>& vals,
            const std::vector<const char*>&) -> bool {
            null_seen = (vals[1] == nullptr);
            return true;
        });
    CHECK(null_seen, "NULL cell returned as nullptr");
}

static void testColumnMismatchThrows() {
    std::cout << "\n=== Column mismatch ===\n";
    Database db;
    db.createTable({makeCol("A",ColType::INT), makeCol("B",ColType::INT)}, "M");
    CHECK_THROW(db.insert("M", {makeVal("1")}, 0),
                "too-few values throws");
    CHECK_THROW(db.insert("M", {makeVal("1"),makeVal("2"),makeVal("3")}, 0),
                "too-many values throws");
}

// ── main ──────────────────────────────────────────────────────────────────────
int main() {
    std::cout << "FlexQL Storage Tests\n"
              << "====================\n";
    testCreateAndInsert();
    testWhereEquals();
    testWhereRange();
    testSelectSpecificCols();
    testInnerJoin();
    testExpiration();
    testNullValues();
    testColumnMismatchThrows();
    std::cout << "\nResults: " << passed << " passed, "
              << failed << " failed\n";
    return failed ? 1 : 0;
}