#include "flexql.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <iostream>

// ── Default row printer ───────────────────────────────────────────────────────
static int printRow(void* /*data*/, int col_count,
                    char** values, char** col_names) {
    for (int i = 0; i < col_count; i++) {
        std::cout << col_names[i] << " = "
                  << (values[i] ? values[i] : "NULL") << "\n";
    }
    std::cout << "\n";
    return 0; // continue
}

// ── main ──────────────────────────────────────────────────────────────────────
int main(int argc, char* argv[]) {
    const char* host = "127.0.0.1";
    int         port = 9000;

    if (argc >= 2) host = argv[1];
    if (argc >= 3) port = std::stoi(argv[2]);

    FlexQL* db = nullptr;
    if (flexql_open(host, port, &db) != FLEXQL_OK) {
        std::cerr << "Cannot connect to FlexQL server at "
                  << host << ":" << port << "\n";
        return 1;
    }
    std::cout << "Connected to FlexQL server\n";

    std::string query;
    std::string line;

    while (true) {
        // Prompt
        if (query.empty()) std::cout << "flexql> ";
        else               std::cout << "     -> ";
        std::cout.flush();

        if (!std::getline(std::cin, line)) {
            std::cout << "\n";
            break;
        }

        // REPL meta-commands
        if (line == ".exit" || line == ".quit") break;

        if (line == ".help") {
            std::cout
                << "Meta-commands:\n"
                << "  .exit / .quit     Close connection and exit\n"
                << "  .help             Show this message\n"
                << "SQL statements end with ';'  (multi-line supported)\n"
                << "EXPIRES extension:\n"
                << "  INSERT INTO t VALUES (v1, v2, EXPIRES <unix_ts>);\n";
            continue;
        }

        if (line.empty()) continue;

        // Accumulate multi-line input
        if (!query.empty()) query += ' ';
        query += line;

        // Execute when the buffer contains a semicolon
        if (query.find(';') != std::string::npos) {
            char* errmsg = nullptr;
            int rc = flexql_exec(db, query.c_str(), printRow, nullptr, &errmsg);
            if (rc != FLEXQL_OK) {
                std::cerr << "Error: "
                          << (errmsg ? errmsg : "unknown error") << "\n";
                flexql_free(errmsg);
            }
            query.clear();
        }
    }

    flexql_close(db);
    std::cout << "Connection closed\n";
    return 0;
}