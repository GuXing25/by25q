#ifndef FLASH_CORE_H
#define FLASH_CORE_H

#include "flash_event.h"
#include "flash_hardware.h"

#include <array>
#include <fstream>
#include <utility>
#include <vector>

struct PendingOperation {
    bool active;
    bool suspended;
    EventType type;
    uint32_t addr;
    uint32_t size;
    uint8_t status_value;
    int status_index;
    int security_index;
    double complete_time;
    double remaining_time;
    std::vector<uint8_t> data;
    std::vector<uint8_t> valid;

    PendingOperation();
};

class FlashCore {
public:
    FlashCore(FlashChip& chip, const FlashConfig& cfg);
    ~FlashCore();

    void execute(FlashEvent& event);
    double get_time() const { return now_us_; }
    bool is_busy() const { return is_wip(); }
    uint8_t status1() const { return sr1_; }
    uint8_t status2() const { return sr2_; }
    uint8_t status3() const { return sr3_; }
    void set_write_protect(bool low) { wp_low_ = low; }

private:
    typedef std::pair<uint32_t, uint32_t> Range;

    FlashChip& chip_;
    FlashConfig cfg_;
    std::fstream storage_;
    double now_us_;

    uint8_t sr1_;
    uint8_t sr2_;
    uint8_t sr3_;
    bool volatile_status_enable_;
    bool reset_enable_;
    bool deep_power_down_;
    bool wp_low_;
    uint8_t wrap_bits_;

    PendingOperation pending_;
    std::array<std::vector<uint8_t>, 3> security_;
    std::array<uint8_t, 8> unique_id_;

    static const uint8_t SR1_WIP = 0x01;
    static const uint8_t SR1_WEL = 0x02;
    static const uint8_t SR1_BP_MASK = 0x7C;
    static const uint8_t SR1_SRP0 = 0x80;
    static const uint8_t SR2_SRP1 = 0x01;
    static const uint8_t SR2_QE = 0x02;
    static const uint8_t SR2_SUS2 = 0x04;
    static const uint8_t SR2_LB1 = 0x08;
    static const uint8_t SR2_LB2 = 0x10;
    static const uint8_t SR2_LB3 = 0x20;
    static const uint8_t SR2_CMP = 0x40;
    static const uint8_t SR2_SUS1 = 0x80;

    void init_storage();
    void recreate_storage();
    void load_page_status();
    uint32_t normalize_addr(uint32_t addr) const;
    uint32_t align_down(uint32_t addr, uint32_t size) const;
    bool range_valid(uint32_t addr, uint32_t len) const;
    bool range_overlaps(uint32_t a, uint32_t len, const Range& r) const;
    std::vector<Range> protected_ranges() const;
    bool is_range_protected(uint32_t addr, uint32_t len) const;
    bool status_register_locked() const;

    bool is_wip() const;
    bool is_wel() const;
    bool qe_enabled() const;
    void set_wip(bool value);
    void set_wel(bool value);
    void set_sus(EventType type, bool value);
    void advance_time(double us);
    double clocks_to_us(double clocks, double freq_mhz) const;
    double read_bus_time(EventType type, uint32_t len) const;
    double program_bus_time(EventType type, uint32_t len) const;
    double internal_time(EventType type, uint32_t len) const;

    void fill_read_buffer(uint8_t* buf, int len, uint32_t addr, EventType type);
    void fill_repeating(uint8_t* buf, int len, uint8_t value);
    void read_status(FlashEvent& event, uint8_t value);
    void read_id(FlashEvent& event, bool dual_or_quad);
    void read_jedec(FlashEvent& event);
    void read_unique_id(FlashEvent& event);
    void read_sfdp(FlashEvent& event);
    void read_security(FlashEvent& event);

    bool require_wel(const char* op);
    bool require_qe(const char* op);
    void start_pending(EventType type,
                       uint32_t addr,
                       uint32_t size,
                       const std::vector<uint8_t>& data,
                       const std::vector<uint8_t>& valid,
                       double internal_us,
                       int status_index = -1,
                       uint8_t status_value = 0,
                       int security_index = -1);
    void complete_pending_if_ready();
    void complete_pending_operation();
    void apply_program();
    void apply_erase(uint32_t addr, uint32_t size);
    void apply_write_status();
    void apply_security_program();
    void apply_security_erase();

    int decode_security_index(uint32_t addr) const;
    bool security_locked(int index) const;
    void reset_device(bool from_command);
    void execute_write_enable();
    void execute_write_disable();
    void execute_write_status(FlashEvent& event, int index);
    void execute_set_burst_with_wrap(FlashEvent& event);
    void execute_read(FlashEvent& event);
    void execute_program(FlashEvent& event);
    void execute_erase(FlashEvent& event);
    void execute_suspend();
    void execute_resume();
    void execute_deep_power_down();
    void execute_release_power_down(FlashEvent& event);
    void execute_enable_reset();
    void execute_reset();
    void execute_wait(FlashEvent& event);
};

#endif
