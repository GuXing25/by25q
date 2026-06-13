#ifndef FLASH_EVENT_H
#define FLASH_EVENT_H

#include "config_parser.h"

#include <cstdint>
#include <vector>

enum EventType {
    WRITE_ENABLE,
    WRITE_DISABLE,
    READ_STATUS_1,
    READ_STATUS_2,
    READ_STATUS_3,
    WRITE_STATUS_1,
    WRITE_STATUS_2,
    WRITE_STATUS_3,
    WRITE_ENABLE_VOLATILE_STATUS,

    READ_DATA,
    FAST_READ,
    DUAL_OUTPUT_FAST_READ,
    DUAL_IO_FAST_READ,
    QUAD_OUTPUT_FAST_READ,
    QUAD_IO_FAST_READ,
    QUAD_IO_WORD_FAST_READ,
    SET_BURST_WITH_WRAP,

    PAGE_PROGRAM,
    QUAD_PAGE_PROGRAM,
    FAST_PAGE_PROGRAM,
    SECTOR_ERASE,
    BLOCK_ERASE_32K,
    BLOCK_ERASE_64K,
    CHIP_ERASE,
    PROGRAM_ERASE_SUSPEND,
    PROGRAM_ERASE_RESUME,

    DEEP_POWER_DOWN_CMD,
    RELEASE_POWER_DOWN,
    READ_DEVICE_ID,
    READ_MANUFACTURER_DEVICE_ID,
    READ_MANUFACTURER_DEVICE_ID_DUAL,
    READ_MANUFACTURER_DEVICE_ID_QUAD,
    READ_JEDEC_ID,
    READ_UNIQUE_ID,

    READ_SECURITY_REGISTER,
    ERASE_SECURITY_REGISTER,
    PROGRAM_SECURITY_REGISTER,
    READ_SFDP,

    ENABLE_RESET,
    RESET_DEVICE,
    WAIT
};

// Compatibility aliases used by the simpler flash projects.
static const EventType READ = READ_DATA;
static const EventType WRITE = PAGE_PROGRAM;
static const EventType ERASE = SECTOR_ERASE;

class FlashEvent {
public:
    FlashEvent(EventType type = WAIT,
               uint32_t addr = 0,
               double start = 0.0,
               const FlashConfig* cfg = nullptr,
               uint8_t* buf = nullptr,
               int len = 0,
               double wait_us = 0.0);

    EventType getType() const { return type_; }
    uint32_t getAddr() const { return addr_; }
    double getStart() const { return start_; }
    double getDuration() const { return duration_; }
    double getEnd() const { return end_; }
    double getWaitUs() const { return wait_us_; }
    int getLen() const { return len_; }

    uint8_t* getBuf();
    const uint8_t* getBuf() const;
    const std::vector<uint8_t>& ownedData() const { return owned_data_; }

    static const char* name(EventType type);

private:
    EventType type_;
    uint32_t addr_;
    double start_;
    double duration_;
    double end_;
    double wait_us_;
    uint8_t* external_buf_;
    int len_;
    std::vector<uint8_t> owned_data_;

    static bool owns_payload(EventType type);
    static double estimate_duration(EventType type, const FlashConfig* cfg, int len, double wait_us);
};

#endif
