#ifndef FTL_H
#define FTL_H

#include "flash_core.h"
#include "flash_event.h"

#include <queue>
#include <unordered_map>

// Controller/FTL facade used by the existing flash projects.
// BY25Q64AS is a byte-addressed NOR device, so submit() accepts byte addresses.
// submit_lba() is kept as a convenience wrapper that maps logical pages to
// page-sized byte addresses.
class FTL {
public:
    FTL(FlashCore& core, const FlashConfig& cfg);

    uint32_t map_lba(uint32_t lba);
    void submit(EventType type, uint32_t addr = 0, uint8_t* buf = nullptr, int len = 0);
    void submit_lba(EventType type, uint32_t lba, uint8_t* buf = nullptr, int len = 0);
    void wait(double us);
    void run();

private:
    FlashCore& core_;
    const FlashConfig& cfg_;
    std::queue<FlashEvent> queue_;
    std::unordered_map<uint32_t, uint32_t> map_;
};

#endif
