#pragma once

#include "ast.h"
#include <string>
#include <stdexcept>

// Thrown on parse errors
struct ParseError : std::runtime_error {
    explicit ParseError(const std::string& msg) : std::runtime_error(msg) {}
};

/**
 * Parse a SQL string into a Statement.
 * Throws ParseError on failure.
 * Supported: CREATE TABLE, INSERT INTO, SELECT (with WHERE, INNER JOIN).
 */
Statement parseSQL(const std::string& sql);