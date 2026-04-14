#include "cache.h"
#include <iostream>
#include <string>
#include <cassert>

static int passed = 0, failed = 0;

#define CHECK(cond, msg) \
    do { \
        if (cond) { std::cout << "  PASS: " << (msg) << "\n"; ++passed; } \
        else      { std::cout << "  FAIL: " << (msg) \
                              << "  (line " << __LINE__ << ")\n"; ++failed; } \
    } while(0)

static CachedResult makeResult(const std::vector<std::string>& cols,
                               const std::vector<std::vector<std::string>>& rows) {
    CachedResult cr;
    cr.col_names = cols;
    cr.rows      = rows;
    cr.is_null.resize(rows.size(),
                      std::vector<bool>(cols.size(), false));
    return cr;
}

static void testBasicGetPut() {
    std::cout << "\n=== Basic get/put ===\n";
    LRUCache c(4);

    CHECK(c.get("SELECT * FROM T") == nullptr, "miss before put");

    c.put("SELECT * FROM T", makeResult({"ID","NAME"}, {{"1","Alice"},{"2","Bob"}}));
    auto* r = c.get("SELECT * FROM T");
    CHECK(r != nullptr,              "hit after put");
    CHECK(r->rows.size() == 2,       "2 rows in cache");
    CHECK(r->col_names[0] == "ID",   "col name preserved");
    CHECK(r->rows[0][1] == "Alice",  "row value preserved");
}

static void testLRUEviction() {
    std::cout << "\n=== LRU eviction ===\n";
    LRUCache c(3);

    c.put("Q1", makeResult({"A"}, {{"1"}}));
    c.put("Q2", makeResult({"A"}, {{"2"}}));
    c.put("Q3", makeResult({"A"}, {{"3"}}));
    CHECK(c.size() == 3, "size == 3 after 3 puts");

    // Access Q1 to make it MRU; Q2 becomes LRU
    c.get("Q1");

    // Adding Q4 should evict Q2 (LRU)
    c.put("Q4", makeResult({"A"}, {{"4"}}));
    CHECK(c.size() == 3,              "size still 3 after eviction");
    CHECK(c.get("Q1") != nullptr,     "Q1 still in cache (was MRU)");
    CHECK(c.get("Q2") == nullptr,     "Q2 evicted (was LRU)");
    CHECK(c.get("Q3") != nullptr,     "Q3 still in cache");
    CHECK(c.get("Q4") != nullptr,     "Q4 in cache");
}

static void testUpdateExisting() {
    std::cout << "\n=== Update existing entry ===\n";
    LRUCache c(4);

    c.put("Q", makeResult({"A"}, {{"old"}}));
    c.put("Q", makeResult({"A"}, {{"new"}}));
    CHECK(c.size() == 1, "size still 1 after update");
    auto* r = c.get("Q");
    CHECK(r != nullptr && r->rows[0][0] == "new", "updated value returned");
}

static void testInvalidate() {
    std::cout << "\n=== Invalidate by table name ===\n";
    LRUCache c(10);

    c.put("SELECT * FROM STUDENT",              makeResult({"ID"}, {{"1"}}));
    c.put("SELECT * FROM STUDENT WHERE ID = 1", makeResult({"ID"}, {{"1"}}));
    c.put("SELECT * FROM DEPT",                 makeResult({"ID"}, {{"10"}}));

    c.invalidate("STUDENT");
    CHECK(c.get("SELECT * FROM STUDENT")              == nullptr, "STUDENT query invalidated");
    CHECK(c.get("SELECT * FROM STUDENT WHERE ID = 1") == nullptr, "STUDENT WHERE invalidated");
    CHECK(c.get("SELECT * FROM DEPT")                 != nullptr, "DEPT query intact");
}

static void testCapacityOne() {
    std::cout << "\n=== Capacity 1 ===\n";
    LRUCache c(1);
    c.put("A", makeResult({"X"}, {{"1"}}));
    c.put("B", makeResult({"X"}, {{"2"}}));
    CHECK(c.get("A") == nullptr, "A evicted");
    CHECK(c.get("B") != nullptr, "B retained");
}

int main() {
    std::cout << "FlexQL Cache Tests\n"
              << "==================\n";
    testBasicGetPut();
    testLRUEviction();
    testUpdateExisting();
    testInvalidate();
    testCapacityOne();
    std::cout << "\nResults: " << passed << " passed, "
              << failed << " failed\n";
    return failed ? 1 : 0;
}