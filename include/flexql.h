#pragma once

#include <cstdint>

// ── Error codes ──────────────────────────────────────────────────────────────
#define FLEXQL_OK    0
#define FLEXQL_ERROR 1

// ── Opaque database handle (defined in client.cpp) ───────────────────────────
struct FlexQL;

// ── Public C-compatible API ──────────────────────────────────────────────────
extern "C" {

/**
 * Opens a connection to the FlexQL server.
 * @param host  Hostname or IP (e.g. "127.0.0.1")
 * @param port  Port number     (e.g. 9000)
 * @param db    Out-param: allocated handle on success
 * Returns FLEXQL_OK or FLEXQL_ERROR.
 */
int flexql_open(const char *host, int port, FlexQL **db);

/**
 * Closes the connection and frees all resources.
 */
int flexql_close(FlexQL *db);

/**
 * Executes an SQL statement.
 * For SELECT, callback is invoked once per result row.
 * Callback returns 0 to continue, 1 to abort.
 * On error *errmsg is set to a malloc'd string — free with flexql_free().
 */
int flexql_exec(
    FlexQL      *db,
    const char  *sql,
    int        (*callback)(void *data, int col_count,
                           char **values, char **col_names),
    void        *arg,
    char       **errmsg
);

/** Frees memory allocated by the FlexQL API (e.g. errmsg). */
void flexql_free(void *ptr);

} // extern "C"