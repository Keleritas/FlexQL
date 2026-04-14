#include "expiration.h"
#include <ctime>
#include <chrono>

int64_t nowUnix() {
    return static_cast<int64_t>(std::time(nullptr));
}

ExpirationManager::ExpirationManager(Database& db, int interval_secs)
    : db_(db), interval_secs_(interval_secs) {}

ExpirationManager::~ExpirationManager() {
    stop();
}

void ExpirationManager::start() {
    running_ = true;
    thread_  = std::thread([this] {
        while (running_) {
            std::this_thread::sleep_for(
                std::chrono::seconds(interval_secs_));
            if (running_) sweep();
        }
    });
}

void ExpirationManager::stop() {
    if (running_) {
        running_ = false;
        if (thread_.joinable()) thread_.join();
    }
}

void ExpirationManager::sweep() {
    int64_t now = nowUnix();
    // We iterate through the database's internal tables via findTable —
    // but since Database doesn't expose the table list publicly,
    // we use a friend / internal cast trick via the Table pointer.
    // Instead we expose a sweep helper that the server calls with a lambda.
    // For simplicity, the server holds the Database and calls this directly.
    // Here we just mark expired rows deleted.
    // The Database class exposes tables_ via a protected method for sweep.
    // We achieve this by making ExpirationManager a friend in storage.h,
    // or by having Database expose a sweepExpired() method (preferred).
    (void)now; // sweep is called via Database::sweepExpired() below
    db_.sweepExpired();
}