#include "flash_hardware.h"

#include <stdexcept>

Page::Page() : status(FREE), program_count(0) {}

FlashChip::FlashChip(const FlashConfig& config)
    : cfg(config),
      pages(config.total_pages),
      state(STATE_IDLE),
      busy(false),
      current_time(0.0) {}

uint32_t FlashChip::page_index(uint32_t addr) const {
    if (addr >= cfg.memory_size) {
        throw std::out_of_range("address outside BY25Q array");
    }
    return addr / cfg.page_size;
}

Page& FlashChip::page_for_addr(uint32_t addr) {
    return pages.at(page_index(addr));
}

const Page& FlashChip::page_for_addr(uint32_t addr) const {
    return pages.at(page_index(addr));
}
