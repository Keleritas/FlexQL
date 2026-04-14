#pragma once

#include <string>
#include <vector>
#include <list>
#include <unordered_map>
#include <functional>

// ── Cached result: one result set ────────────────────────────────────────────
struct CachedResult {
    std::vector<std::string>              col_names;
    std::vector<std::vector<std::string>> rows;      // rows[r][c] = value (empty = NULL)
    std::vector<std::vector<bool>>        is_null;   // is_null[r][c]
};

// ── LRU cache ─────────────────────────────────────────────────────────────────
class LRUCache {
public:
    explicit LRUCache(size_t capacity);
    ~LRUCache() = default;

    // Returns nullptr on miss
    const CachedResult* get(const std::string& key);

    // Store (makes a copy)
    void put(const std::string& key, CachedResult result);

    // Invalidate all entries whose key contains table_name
    void invalidate(const std::string& table_name);

    size_t size()     const { return map_.size(); }
    size_t capacity() const { return capacity_; }

private:
    using List    = std::list<std::pair<std::string, CachedResult>>;
    using ListIt  = List::iterator;

    size_t                              capacity_;
    List                                lru_list_;    // front = MRU
    std::unordered_map<std::string, ListIt> map_;

    void evict();
};