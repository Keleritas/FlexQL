#include "flexql.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <chrono>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>

static int passed = 0, failed = 0;
static pid_t server_pid = -1;

#define CHECK(cond, msg) \
    do { \
        if (cond) { std::cout << "  PASS: " << (msg) << "\n"; ++passed; } \
        else      { std::cout << "  FAIL: " << (msg) \
                              << "  (line " << __LINE__ << ")\n"; ++failed; } \
    } while(0)

static void stopServer() {
    if (server_pid > 0) {
        kill(server_pid, SIGTERM);
        waitpid(server_pid, nullptr, 0);
        server_pid = -1;
    }
}

static bool startServer(int port) {
    server_pid = fork();
    if (server_pid == 0) {
        // Child: exec the server
        char port_str[16];
        snprintf(port_str, sizeof(port_str), "%d", port);
        execl("./bin/flexql-server", "flexql-server", port_str, nullptr);
        _exit(1);
    }
    if (server_pid < 0) return false;
    // Give server time to bind
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    return true;
}

// ── Row collector ─────────────────────────────────────────────────────────────
struct Rows {
    std::vector<std::vector<std::string>> data;
    std::vector<std::string>              cols;

    static int collect(void* arg, int col_count,
                       char** values, char** col_names) {
        auto* self = static_cast<Rows*>(arg);
        if (self->cols.empty())
            for (int i = 0; i < col_count; i++)
                self->cols.push_back(col_names[i]);
        std::vector<std::string> row;
        for (int i = 0; i < col_count; i++)
            row.push_back(values[i] ? values[i] : "NULL");
        self->data.push_back(std::move(row));
        return 0;
    }
};

static int exec(FlexQL* db, const char* sql,
                int(*cb)(void*,int,char**,char**) = nullptr,
                void* arg = nullptr) {
    char* err = nullptr;
    int rc = flexql_exec(db, sql, cb, arg, &err);
    if (rc != FLEXQL_OK) {
        std::cerr << "    SQL error [" << sql << "]: "
                  << (err ? err : "?") << "\n";
        flexql_free(err);
    }
    return rc;
}

// ── Tests ─────────────────────────────────────────────────────────────────────
static void testBasicCRUD(FlexQL* db) {
    std::cout << "\n=== Basic CRUD ===\n";

    CHECK(exec(db,
        "CREATE TABLE STUDENT(ID INT PRIMARY KEY NOT NULL, "
        "NAME TEXT NOT NULL);") == FLEXQL_OK, "CREATE TABLE");

    CHECK(exec(db, "INSERT INTO STUDENT VALUES (1, 'Alice');") == FLEXQL_OK,
          "INSERT row 1");
    CHECK(exec(db, "INSERT INTO STUDENT VALUES (2, 'Bob');") == FLEXQL_OK,
          "INSERT row 2");
    CHECK(exec(db, "INSERT INTO STUDENT VALUES (3, 'Carol');") == FLEXQL_OK,
          "INSERT row 3");

    Rows all;
    CHECK(exec(db, "SELECT * FROM STUDENT;", Rows::collect, &all) == FLEXQL_OK,
          "SELECT *");
    CHECK(all.data.size() == 3, "3 rows returned");
    CHECK(all.cols[0] == "ID" && all.cols[1] == "NAME", "column names correct");

    Rows one;
    CHECK(exec(db, "SELECT * FROM STUDENT WHERE ID = 2;", Rows::collect, &one)
          == FLEXQL_OK, "SELECT WHERE ID=2");
    CHECK(one.data.size() == 1,              "1 row matched");
    CHECK(one.data[0][1] == "Bob",           "matched row NAME == Bob");

    // Specific columns
    Rows names;
    CHECK(exec(db, "SELECT NAME FROM STUDENT;", Rows::collect, &names)
          == FLEXQL_OK, "SELECT NAME");
    CHECK(names.data.size() == 3,        "3 names");
    CHECK(names.cols.size() == 1,        "only NAME column");
    CHECK(names.cols[0] == "NAME",       "column == NAME");
}

static void testInnerJoin(FlexQL* db) {
    std::cout << "\n=== INNER JOIN ===\n";

    exec(db, "CREATE TABLE DEPT(DID INT PRIMARY KEY, DNAME TEXT);");
    exec(db, "CREATE TABLE EMP(EID INT PRIMARY KEY, DEPT_ID INT, ENAME TEXT);");

    exec(db, "INSERT INTO DEPT VALUES (10, 'Engineering');");
    exec(db, "INSERT INTO DEPT VALUES (20, 'Marketing');");
    exec(db, "INSERT INTO EMP VALUES (1, 10, 'Alice');");
    exec(db, "INSERT INTO EMP VALUES (2, 10, 'Bob');");
    exec(db, "INSERT INTO EMP VALUES (3, 20, 'Carol');");

    Rows joined;
    CHECK(exec(db,
        "SELECT * FROM DEPT INNER JOIN EMP ON DEPT.DID = EMP.DEPT_ID;",
        Rows::collect, &joined) == FLEXQL_OK, "INNER JOIN executes");
    CHECK(joined.data.size() == 3, "JOIN returns 3 rows");

    Rows filtered;
    exec(db,
        "SELECT * FROM DEPT INNER JOIN EMP ON DEPT.DID = EMP.DEPT_ID "
        "WHERE DEPT_ID = 10;",
        Rows::collect, &filtered);
    CHECK(filtered.data.size() == 2, "JOIN + WHERE returns 2 rows");
}

static void testCaching(FlexQL* db) {
    std::cout << "\n=== Query caching ===\n";

    // Run same query twice — second hit should come from cache
    Rows r1, r2;
    exec(db, "SELECT * FROM STUDENT WHERE ID = 1;", Rows::collect, &r1);
    exec(db, "SELECT * FROM STUDENT WHERE ID = 1;", Rows::collect, &r2);
    CHECK(r1.data.size() == r2.data.size(), "cached result same row count");
    CHECK(!r1.data.empty() &&
          r1.data[0][0] == r2.data[0][0], "cached result same value");

    // After INSERT, cache should be invalidated
    exec(db, "INSERT INTO STUDENT VALUES (99, 'Zara');");
    Rows r3;
    exec(db, "SELECT * FROM STUDENT;", Rows::collect, &r3);
    // r3 must include the new row (not stale cached)
    bool found = false;
    for (auto& row : r3.data) if (row[1] == "Zara") { found = true; break; }
    CHECK(found, "cache invalidated after INSERT");
}

static void testExpiration(FlexQL* db) {
    std::cout << "\n=== Row expiration ===\n";
    exec(db, "CREATE TABLE TTLTEST(V TEXT);");

    exec(db, "INSERT INTO TTLTEST VALUES ('live');");

    // Expire in 1 second from now - but use a past timestamp directly
    // to test immediately
    int64_t past = (int64_t)time(nullptr) - 5;
    std::string expired_sql =
        "INSERT INTO TTLTEST VALUES ('dead', EXPIRES " +
        std::to_string(past) + ");";
    // Note: EXPIRES is an extra arg, so table has only 1 col.
    // We must use a 1-col table for this test.
    exec(db, "CREATE TABLE EXPTEST(V TEXT);");
    exec(db, "INSERT INTO EXPTEST VALUES ('live');");
    std::string exp_sql = "INSERT INTO EXPTEST VALUES ('dead', EXPIRES " +
                          std::to_string(past) + ");";
    // INSERT with EXPIRES - the EXPIRES is stripped from values
    flexql_exec(db, exp_sql.c_str(), nullptr, nullptr, nullptr);

    // Wait for expiration sweep (server sweeps every 1s)
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));

    Rows r;
    exec(db, "SELECT * FROM EXPTEST;", Rows::collect, &r);
    CHECK(r.data.size() == 1,  "expired row removed");
    CHECK(!r.data.empty() &&
          r.data[0][0] == "live", "live row remains");
}

static void testErrors(FlexQL* db) {
    std::cout << "\n=== Error handling ===\n";

    char* err = nullptr;
    int rc = flexql_exec(db, "SELECT * FROM NONEXISTENT;",
                         nullptr, nullptr, &err);
    CHECK(rc == FLEXQL_ERROR, "SELECT unknown table returns error");
    CHECK(err != nullptr,     "error message set");
    flexql_free(err);

    err = nullptr;
    rc = flexql_exec(db, "DROP TABLE STUDENT;", nullptr, nullptr, &err);
    CHECK(rc == FLEXQL_ERROR, "unsupported statement returns error");
    flexql_free(err);
}

static void testMultiClient(int port) {
    std::cout << "\n=== Multi-client concurrency ===\n";

    // Spawn 4 clients, each inserting 25 rows into a shared table
    const int N_CLIENTS = 4;
    const int N_ROWS    = 25;

    FlexQL* admin = nullptr;
    flexql_open("127.0.0.1", port, &admin);
    exec(admin, "CREATE TABLE CONCURRENT(ID INT, VAL TEXT);");
    flexql_close(admin);

    std::vector<std::thread> threads;
    for (int t = 0; t < N_CLIENTS; t++) {
        threads.emplace_back([port, t, N_ROWS]() {
            FlexQL* db2 = nullptr;
            if (flexql_open("127.0.0.1", port, &db2) != FLEXQL_OK) return;
            for (int i = 0; i < N_ROWS; i++) {
                int id = t * N_ROWS + i;
                std::string sql = "INSERT INTO CONCURRENT VALUES (" +
                                  std::to_string(id) + ", 'v');";
                flexql_exec(db2, sql.c_str(), nullptr, nullptr, nullptr);
            }
            flexql_close(db2);
        });
    }
    for (auto& th : threads) th.join();

    FlexQL* reader = nullptr;
    flexql_open("127.0.0.1", port, &reader);
    Rows r;
    exec(reader, "SELECT * FROM CONCURRENT;", Rows::collect, &r);
    flexql_close(reader);

    CHECK(r.data.size() == (size_t)(N_CLIENTS * N_ROWS),
          "all concurrent rows inserted correctly");
}

// ── main ──────────────────────────────────────────────────────────────────────
int main() {
    std::cout << "FlexQL Integration Tests\n"
              << "========================\n";

    const int PORT = 19000;
    if (!startServer(PORT)) {
        std::cerr << "Failed to start server\n";
        return 1;
    }

    FlexQL* db = nullptr;
    for (int attempt = 0; attempt < 10; attempt++) {
        if (flexql_open("127.0.0.1", PORT, &db) == FLEXQL_OK) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!db) {
        std::cerr << "Could not connect to test server\n";
        stopServer();
        return 1;
    }

    testBasicCRUD(db);
    testInnerJoin(db);
    testCaching(db);
    testExpiration(db);
    testErrors(db);
    flexql_close(db);

    testMultiClient(PORT);

    stopServer();

    std::cout << "\nResults: " << passed << " passed, "
              << failed << " failed\n";
    return failed ? 1 : 0;
}