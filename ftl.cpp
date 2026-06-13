#include "ftl.h"

#include <iostream>

FTL::FTL(FlashCore& core, const FlashConfig& cfg) : core_(core), cfg_(cfg), queue_(), map_() {}

uint32_t FTL::map_lba(uint32_t lba) {
    auto it = map_.find(lba);
    if (it != map_.end()) return it->second;
    uint32_t page = lba % cfg_.total_pages;
    uint32_t addr = page * cfg_.page_size;
    map_[lba] = addr;
    return addr;
}

void FTL::submit(EventType type, uint32_t addr, uint8_t* buf, int len) {
    queue_.push(FlashEvent(type, addr, core_.get_time(), &cfg_, buf, len));
}

void FTL::submit_lba(EventType type, uint32_t lba, uint8_t* buf, int len) {
    submit(type, map_lba(lba), buf, len);
}

void FTL::wait(double us) {
    queue_.push(FlashEvent(WAIT, 0, core_.get_time(), &cfg_, nullptr, 0, us));
}

void FTL::run() {
    std::cout << "\n=== Run Simulation ===\n";
    while (!queue_.empty()) {
        FlashEvent event = queue_.front();
        queue_.pop();
        core_.execute(event);
    }
    std::cout << "Done. Time: " << static_cast<long long>(core_.get_time() + 0.5) << " us\n";
}
