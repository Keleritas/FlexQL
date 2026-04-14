#include "flexql.h"
#include <iostream>
#include <string>
#include <chrono>
#include <cstdlib>
#include <cstdio>

using Clock = std::chrono::steady_clock;
using Ms    = std::chrono::milliseconds;

static double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(
        Clock::now() - start).count();
}

static int countRows(void* arg, int, char**, char**) {
    (*static_cast<int*>(arg))++;
    return 0;
}

int main(int argc, char* argv[]) {
    const char* host   = argc >= 2 ? argv[1] : "127.0.0.1";
    int         port   = argc >= 3 ? std::stoi(argv[2]) : 9000;
    int         N      = argc >= 4 ? std::stoi(argv[3]) : 1000000; // default 1M

    std::cout << "FlexQL Benchmark\n"
              << "================\n"
              << "Server : " << host << ":" << port << "\n"
              << "Rows   : " << N    << "\n\n";

    FlexQL* db = nullptr;
    if (flexql_open(host, port, &db) != FLEXQL_OK) {
        std::cerr << "Cannot connect to " << host << ":" << port << "\n";
        return 1;
    }

    char* err = nullptr;

    // ── Schema ────────────────────────────────────────────────────────────────
    flexql_exec(db,
        "CREATE TABLE BENCH("
        "  ID    INT PRIMARY KEY NOT NULL,"
        "  NAME  VARCHAR(64)     NOT NULL,"
        "  SCORE DECIMAL         NOT NULL"
        ");",
        nullptr, nullptr, &err);
    if (err) { std::cerr << "CREATE: " << err << "\n"; flexql_free(err); err = nullptr; }

    // ── INSERT benchmark ──────────────────────────────────────────────────────
    std::cout << "Inserting " << N << " rows...\n";
    auto t0 = Clock::now();

    char sql[256];
    for (int i = 0; i < N; i++) {
        snprintf(sql, sizeof(sql),
                 "INSERT INTO BENCH VALUES (%d, 'user%d', %d);",
                 i, i, i % 100);
        flexql_exec(db, sql, nullptr, nullptr, nullptr);

        if ((i + 1) % 100000 == 0) {
            double ms = elapsed_ms(t0);
            std::cout << "  " << (i+1) << " rows  ("
                      << (int)((i+1) / (ms/1000.0)) << " rows/s)\n";
        }
    }
    double insert_ms = elapsed_ms(t0);
    double insert_rps = N / (insert_ms / 1000.0);

    std::cout << "\nINSERT results:\n"
              << "  Total time : " << (int)insert_ms   << " ms\n"
              << "  Throughput : " << (int)insert_rps  << " rows/s\n\n";

    // ── SELECT * benchmark (full scan) ────────────────────────────────────────
    std::cout << "SELECT * (full scan)...\n";
    int row_count = 0;
    auto t1 = Clock::now();
    flexql_exec(db, "SELECT * FROM BENCH;", countRows, &row_count, nullptr);
    double scan_ms  = elapsed_ms(t1);

    std::cout << "SELECT * results:\n"
              << "  Rows returned : " << row_count      << "\n"
              << "  Total time    : " << (int)scan_ms   << " ms\n"
              << "  Throughput    : " << (int)(row_count / (scan_ms/1000.0))
              << " rows/s\n\n";

    // ── SELECT WHERE PK (index lookup) ────────────────────────────────────────
    std::cout << "SELECT WHERE ID = <pk>  (1000 random lookups)...\n";
    int found = 0;
    auto t2 = Clock::now();
    for (int i = 0; i < 1000; i++) {
        int id = rand() % N;
        snprintf(sql, sizeof(sql),
                 "SELECT * FROM BENCH WHERE ID = %d;", id);
        int cnt = 0;
        flexql_exec(db, sql, countRows, &cnt, nullptr);
        found += cnt;
    }
    double pk_ms = elapsed_ms(t2);

    std::cout << "PK lookup results:\n"
              << "  Rows found    : " << found              << " / 1000\n"
              << "  Total time    : " << (int)pk_ms         << " ms\n"
              << "  Avg per query : " << pk_ms / 1000.0     << " ms\n\n";

    // ── SELECT WHERE non-PK (scan + filter) ───────────────────────────────────
    std::cout << "SELECT WHERE SCORE = 42  (non-PK filter)...\n";
    int score_count = 0;
    auto t3 = Clock::now();
    flexql_exec(db, "SELECT * FROM BENCH WHERE SCORE = 42;",
                countRows, &score_count, nullptr);
    double filter_ms = elapsed_ms(t3);

    std::cout << "Non-PK filter results:\n"
              << "  Rows matched  : " << score_count           << "\n"
              << "  Total time    : " << (int)filter_ms        << " ms\n\n";

    // ── Cache benefit (same query twice) ──────────────────────────────────────
    std::cout << "Cache test  (SELECT WHERE SCORE = 99, repeated)...\n";
    int c1 = 0, c2 = 0;
    auto t4 = Clock::now();
    flexql_exec(db, "SELECT * FROM BENCH WHERE SCORE = 99;", countRows, &c1, nullptr);
    double cold_ms = elapsed_ms(t4);

    auto t5 = Clock::now();
    flexql_exec(db, "SELECT * FROM BENCH WHERE SCORE = 99;", countRows, &c2, nullptr);
    double hot_ms = elapsed_ms(t5);

    std::cout << "Cache results:\n"
              << "  Cold (first)  : " << cold_ms << " ms  (" << c1 << " rows)\n"
              << "  Hot  (cached) : " << hot_ms  << " ms  (" << c2 << " rows)\n"
              << "  Speedup       : " << (cold_ms > 0 ? cold_ms / hot_ms : 0)
              << "x\n\n";

    flexql_close(db);
    return 0;
}