#ifndef FLASH_HARDWARE_H
#define FLASH_HARDWARE_H

#include "config_parser.h"

#include <cstdint>
#include <vector>

enum PageStatus {
    FREE,
    VALID
};

struct Page {
    PageStatus status;
    uint32_t program_count;

    Page();
};

enum ChipState {
    STATE_IDLE,
    STATE_ACTIVE,
    STATE_BUSY,
    STATE_DEEP_POWER_DOWN
};

// Metadata model for the BY25Q64AS array. The actual non-volatile bytes live
// in FlashCore's storage file, matching the style used by the existing models.
struct FlashChip {
    FlashConfig cfg;
    std::vector<Page> pages;
    ChipState state;
    bool busy;
    double current_time;

    explicit FlashChip(const FlashConfig& config);

    uint32_t page_index(uint32_t addr) const;
    Page& page_for_addr(uint32_t addr);
    const Page& page_for_addr(uint32_t addr) const;
};

#endif
