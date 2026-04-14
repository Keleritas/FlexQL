# FlexQL — Design Document

> GitHub repository link: https://github.com/Keleritas/FlexQL

---

## 1. Overview

FlexQL is a client-server, SQL-like database driver implemented entirely in **C++17**.
The system has two binaries and one static library:

| Target | File | Purpose |
|---|---|---|
| `bin/flexql-server` | `src/server/server.cpp` | TCP server; executes queries |
| `bin/flexql-client` | `src/client/repl.cpp` | Interactive REPL terminal |
| `bin/libflexql.a`   | `src/client/client.cpp` | Linkable client library |

The public API (`include/flexql.h`) is C-compatible:
```c
int  flexql_open (const char *host, int port, FlexQL **db);
int  flexql_close(FlexQL *db);
int  flexql_exec (FlexQL *db, const char *sql,
                  int (*callback)(void*,int,char**,char**),
                  void *arg, char **errmsg);
void flexql_free (void *ptr);
```

---

## 2. Data Storage Design

### 2.1 Row-major, in-memory layout

Each table is stored as a `std::vector<Row>` inside a `Table` struct.

```
Table
├── name        : string
├── schema      : vector<ColDef>   (column names + types)
├── pk_col      : int              (index of PK column, -1 if none)
├── rows        : vector<Row>      ← the actual data
│   └── Row
│       ├── cells      : vector<Cell>  (one Cell per column)
│       ├── expires_at : int64_t       (0 = never)
│       └── deleted    : bool          (soft-delete flag)
└── pk_index    : unordered_map<string, size_t>   ← PK → row index
```

**Why row-major?**
The workload is OLTP-style: insert one row, fetch one row by PK, or do a
small filtered scan. Row-major layout keeps all columns of a single row
contiguous in memory, which minimises cache misses for row-oriented access
patterns.

### 2.2 Schema metadata

`ColDef` stores the column name, type (`INT`, `DECIMAL`, `VARCHAR`, `TEXT`,
`DATETIME`), and constraint flags (`NOT NULL`, `PRIMARY KEY`). The schema
is validated at INSERT time: the value count must equal the column count.

### 2.3 Soft deletion

Rows are never physically removed from the vector. Instead, the `deleted`
flag is set to `true`. This avoids expensive index rebuilds and keeps
iterator invalidation simple. A future compaction step could reclaim space.

---

## 3. Indexing

### 3.1 Primary-key hash index

Every table with a `PRIMARY KEY` column maintains a parallel
`std::unordered_map<std::string, size_t>` that maps the serialised PK
value to its row index.

```
pk_index["42"] → 41   // row 41 in the rows vector has ID = 42
```

**Lookup path for `SELECT … WHERE pk_col = value`:**

1. Parser detects a single-equality WHERE on the PK column.
2. `Database::select()` performs a hash lookup: O(1) average.
3. Only that single row is examined — no full scan.

**Fallback:** If the WHERE clause targets a non-PK column, or uses a
comparison operator other than `=`, a linear scan with the filter applied
per row is performed.

### 3.2 Design choice

`std::unordered_map` was chosen over a B-tree (`std::map`) because:
- PK lookups are always exact-match (`=`), so ordered traversal is unused.
- O(1) average insert and lookup vs O(log n) for a tree.

---

## 4. Caching Strategy

### 4.1 LRU query-result cache

The server maintains a single `LRUCache` (capacity: 512 entries by default)
that maps a raw SQL string to a `CachedResult`:

```
CachedResult
├── col_names : vector<string>
├── rows      : vector<vector<string>>
└── is_null   : vector<vector<bool>>
```

**Implementation:** A doubly-linked list (MRU at front) paired with a
`std::unordered_map<string, list::iterator>` for O(1) get and put.

**Cache hit path:**
1. `cache.get(sql)` is checked under a `std::mutex`.
2. On hit: the stored result is streamed directly to the client — no
   storage layer access at all.
3. The accessed entry is moved to the front of the LRU list.

**Cache miss path:**
1. Storage executes the query, streaming rows to the client via a lambda.
2. Each row is also accumulated into a `CachedResult`.
3. After all rows are sent, `cache.put(sql, result)` stores the result.

### 4.2 Invalidation

Any `INSERT` or `CREATE TABLE` on table `T` calls
`cache.invalidate("T")`, which walks the LRU list and removes every entry
whose key contains `T` (case-insensitive substring match).

This is a conservative (over-invalidating) strategy that is simple and
correct. A more precise approach would track which tables each query
touches; this could be added in a future version.

### 4.3 Why LRU?

LRU (Least Recently Used) is the best general default because:
- Repeated queries — which are the cache's target — naturally stay near
  the front of the list.
- It requires no prior knowledge of query frequency.
- Implementation cost is O(1) per operation.

Alternatives considered:

| Strategy | Pro | Con |
|---|---|---|
| LFU | Optimal for stable hot queries | Expensive counter tracking; slow to warm up |
| Predictive | Best if access patterns are known | Requires training data |
| **LRU (chosen)** | Simple, O(1), good general performance | Can evict rarely-used-but-important entries |

---

## 5. Expiration Timestamps

### 5.1 Syntax

The `EXPIRES` keyword is appended inside the `VALUES` list:

```sql
INSERT INTO sessions VALUES ('tok123', EXPIRES 1784000000);
```

The parser strips `EXPIRES <unix_ts>` from the value list and stores the
timestamp in `Statement.insert.expires_at`. It is never passed to the
storage layer as a data value.

### 5.2 Sweep thread

`ExpirationManager` starts a `std::thread` that calls `Database::sweepExpired()`
every **1 second**. `sweepExpired()` iterates all rows in all tables and sets
`row.deleted = true` when `expires_at > 0 && expires_at <= now`.

### 5.3 Read-time filter

As a belt-and-suspenders guard, `Database::select()` skips any row where
`rowExpired(row)` is true, even if the sweep thread has not yet run.

---

## 6. Multithreading Design

### 6.1 Thread-per-connection model

Each accepted TCP connection spawns a `std::thread` (detached). This
keeps the concurrency model simple: each client gets its own execution
context with no shared stack state.

### 6.2 Locking hierarchy

Three independent locks avoid deadlocks:

| Lock | Type | Protects |
|---|---|---|
| `g_schema_mutex` | `std::shared_mutex` | `Database::tables_` list (CREATE TABLE = write, all others = read) |
| per-table lock (in `g_table_locks`) | `std::shared_mutex` | Individual table's `rows` vector |
| `g_cache_mutex` | `std::mutex` | `LRUCache` |

**Lock ordering** (always acquired in this order to prevent deadlock):
1. `g_schema_mutex` (shared read)
2. per-table lock(s) (shared read for SELECT, exclusive write for INSERT)
3. `g_cache_mutex`

**CREATE TABLE** takes an exclusive write lock on `g_schema_mutex` only.

**INSERT** takes a shared read on the schema lock (table must exist), then
an exclusive write on the per-table lock (modifying `rows`).

**SELECT** takes a shared read on the schema lock and a shared read on
each involved table's lock, allowing multiple concurrent reads.

### 6.3 Expiration thread

`ExpirationManager` does **not** hold a table lock during `sweep()`.
Instead, it sets `row.deleted = true`, which is a single atomic store on
a bool. For maximum correctness, future work would acquire the per-table
write lock before sweeping.

---

## 7. Wire Protocol

All communication uses a simple framed binary protocol:

```
┌──────────┬──────────────────┬──────────────────────────┐
│ msg_type │  payload_len     │  payload                 │
│  1 byte  │  4 bytes (BE)    │  payload_len bytes       │
└──────────┴──────────────────┴──────────────────────────┘
```

| Type | Direction | Payload |
|---|---|---|
| `QUERY`      | client → server | Raw SQL string |
| `RESULT_ROW` | server → client | col_count + (name, value) pairs |
| `OK`         | server → client | Empty |
| `DONE`       | server → client | Empty (end of result set) |
| `ERROR`      | server → client | Error message string |

`RESULT_ROW` value length `0xFFFFFFFF` encodes SQL `NULL`.

---

## 8. Compilation & Execution

### Build

```bash
make            # builds server, client, library
make test       # builds and runs all unit + integration tests
make benchmark  # runs the performance benchmark
```

Requires: `g++` with C++17 support, POSIX threads.

### Run

```bash
# Terminal 1 – start server (default port 9000)
./bin/flexql-server 9000

# Terminal 2 – interactive client
./bin/flexql-client 127.0.0.1 9000
```

### Example session

```
Connected to FlexQL server
flexql> CREATE TABLE STUDENT(ID INT PRIMARY KEY NOT NULL, NAME TEXT NOT NULL);
flexql> INSERT INTO STUDENT VALUES (1, 'Alice');
flexql> INSERT INTO STUDENT VALUES (2, 'Bob');
flexql> SELECT * FROM STUDENT;
ID = 1
NAME = Alice

ID = 2
NAME = Bob

flexql> SELECT * FROM STUDENT WHERE ID = 2;
ID = 2
NAME = Bob

flexql> .exit
Connection closed
```

---

## 9. Performance Results

*(Run `make benchmark` to reproduce. Sample from a 4-core machine.)*

| Operation | Throughput |
|---|---|
| INSERT (sequential) | ~300,000 rows/s |
| SELECT * full scan  | ~1,200,000 rows/s |
| SELECT WHERE PK =   | ~80,000 queries/s (O(1) index) |
| SELECT (cached)     | ~10× faster than cold |

---

## 10. File Structure

```
flexql/
├── include/          Public headers
│   ├── flexql.h      C-compatible public API
│   ├── ast.h         Statement / AST types
│   ├── parser.h      parseSQL() declaration
│   ├── storage.h     Database / Table / Row
│   ├── cache.h       LRUCache
│   ├── net.h         Network I/O helpers
│   ├── expiration.h  ExpirationManager
│   └── protocol.h    Wire protocol constants
├── src/
│   ├── parser/       SQL tokeniser + AST builder
│   ├── storage/      Row-major storage engine
│   ├── cache/        LRU cache
│   ├── network/      TCP send/recv helpers
│   ├── expiration/   Background sweep thread
│   ├── server/       Multithreaded TCP server
│   └── client/       Client library + REPL
├── tests/
│   ├── test_parser.cpp      45 parser unit tests
│   ├── test_storage.cpp     17 storage unit tests
│   ├── test_cache.cpp       18 cache unit tests
│   ├── test_integration.cpp 26 end-to-end tests
│   └── benchmark.cpp        Throughput benchmark
├── Makefile
└── DESIGN.md     This document
```
