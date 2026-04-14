#pragma once

#include "storage.h"
#include <cstdint>
#include <atomic>
#include <thread>

int64_t nowUnix();

class ExpirationManager {
public:
    ExpirationManager(Database& db, int interval_secs = 1);
    ~ExpirationManager();

    void start();
    void stop();
    void sweep();   // public so it can be called manually in tests

private:
    Database&         db_;
    int               interval_secs_;
    std::atomic<bool> running_{false};
    std::thread       thread_;
};