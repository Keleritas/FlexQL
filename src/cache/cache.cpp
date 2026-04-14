#include "cache.h"
#include <algorithm>
#include <cctype>

LRUCache::LRUCache(size_t capacity) : capacity_(capacity) {}

const CachedResult* LRUCache::get(const std::string& key) {
    auto it = map_.find(key);
    if (it == map_.end()) return nullptr;
    // Move to front (MRU)
    lru_list_.splice(lru_list_.begin(), lru_list_, it->second);
    return &it->second->second;
}

void LRUCache::put(const std::string& key, CachedResult result) {
    auto it = map_.find(key);
    if (it != map_.end()) {
        it->second->second = std::move(result);
        lru_list_.splice(lru_list_.begin(), lru_list_, it->second);
        return;
    }
    if (map_.size() >= capacity_) evict();
    lru_list_.emplace_front(key, std::move(result));
    map_[key] = lru_list_.begin();
}

void LRUCache::evict() {
    if (lru_list_.empty()) return;
    map_.erase(lru_list_.back().first);
    lru_list_.pop_back();
}

void LRUCache::invalidate(const std::string& table_name) {
    // Convert to upper for case-insensitive search
    std::string upper = table_name;
    for (auto& c : upper) c = (char)std::toupper((unsigned char)c);

    auto it = lru_list_.begin();
    while (it != lru_list_.end()) {
        std::string k = it->first;
        for (auto& c : k) c = (char)std::toupper((unsigned char)c);
        if (k.find(upper) != std::string::npos) {
            map_.erase(it->first);
            it = lru_list_.erase(it);
        } else {
            ++it;
        }
    }
}