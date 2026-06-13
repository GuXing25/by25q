#include "flash_core.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {

const uint8_t MANUFACTURER_ID = 0x68;
const uint8_t MEMORY_TYPE_ID = 0x40;
const uint8_t CAPACITY_ID = 0x17;
const uint8_t DEVICE_ID = 0x16;

bool is_program_type(EventType type) {
    return type == PAGE_PROGRAM || type == QUAD_PAGE_PROGRAM ||
           type == FAST_PAGE_PROGRAM || type == PROGRAM_SECURITY_REGISTER;
}

bool is_erase_type(EventType type) {
    return type == SECTOR_ERASE || type == BLOCK_ERASE_32K ||
           type == BLOCK_ERASE_64K || type == CHIP_ERASE ||
           type == ERASE_SECURITY_REGISTER;
}

bool is_status_read(EventType type) {
    return type == READ_STATUS_1 || type == READ_STATUS_2 || type == READ_STATUS_3;
}

long long time_us(double value) {
    return static_cast<long long>(value + 0.5);
}

struct AddressView {
    uint32_t block64;
    uint32_t block32;
    uint32_t sector;
    uint32_t page;
    uint32_t page_offset;
};

AddressView decode_addr(uint32_t addr, const FlashConfig& cfg) {
    AddressView v;
    v.block64 = addr / cfg.block64_size;
    v.block32 = addr / cfg.block32_size;
    v.sector = addr / cfg.sector_size;
    v.page = addr / cfg.page_size;
    v.page_offset = addr % cfg.page_size;
    return v;
}

void print_location(uint32_t addr, const FlashConfig& cfg) {
    AddressView v = decode_addr(addr, cfg);
    std::cout << "Block64=" << v.block64
              << ", Block32=" << v.block32
              << ", Sector=" << v.sector
              << ", Page=" << v.page
              << ", Offset=" << v.page_offset;
}

void print_data_hex(const char* title, const uint8_t* data, int len) {
    std::cout << title << " (" << len << " bytes):\n";
    if (data == nullptr || len <= 0) {
        std::cout << "[空缓冲区]\n";
        return;
    }
    int shown = std::min(len, 16);
    for (int i = 0; i < shown; ++i) {
        std::printf("%02X ", static_cast<unsigned>(data[i]));
    }
    std::printf("\n");
}

const char* erase_name(EventType type) {
    switch (type) {
        case SECTOR_ERASE: return "Sector擦除";
        case BLOCK_ERASE_32K: return "32KB Block擦除";
        case BLOCK_ERASE_64K: return "64KB Block擦除";
        case CHIP_ERASE: return "Chip擦除";
        default: return "擦除";
    }
}

} // namespace

PendingOperation::PendingOperation()
    : active(false),
      suspended(false),
      type(WAIT),
      addr(0),
      size(0),
      status_value(0),
      status_index(-1),
      security_index(-1),
      complete_time(0.0),
      remaining_time(0.0),
      data(),
      valid() {}

FlashCore::FlashCore(FlashChip& chip, const FlashConfig& cfg)
    : chip_(chip),
      cfg_(cfg),
      storage_(),
      now_us_(0.0),
      sr1_(0x00),
      sr2_(0x00),
      sr3_(0x00),
      volatile_status_enable_(false),
      reset_enable_(false),
      deep_power_down_(false),
      wp_low_(false),
      wrap_bits_(0x10),
      pending_(),
      security_(),
      unique_id_{{0x25, 0x64, 0xA5, 0x5A, 0x19, 0x04, 0x20, 0x26}} {
    for (std::size_t i = 0; i < security_.size(); ++i) {
        security_[i].assign(256, 0xFF);
    }
    init_storage();
    std::cout << "[信息] 存储文件已挂载：" << cfg_.storage_file << "\n";
    std::cout << "[时间] 初始时间：0us\n";
    now_us_ += cfg_.t_vsl_us;
    chip_.current_time = now_us_;
}

FlashCore::~FlashCore() {
    if (storage_.is_open()) {
        storage_.flush();
        storage_.close();
    }
}

void FlashCore::init_storage() {
    if (cfg_.reset_storage_on_start) {
        recreate_storage();
        return;
    }

    storage_.open(cfg_.storage_file.c_str(), std::ios::in | std::ios::out | std::ios::binary);
    bool recreate = !storage_.is_open();
    if (!recreate) {
        storage_.seekg(0, std::ios::end);
        std::streamoff size = storage_.tellg();
        recreate = size != static_cast<std::streamoff>(cfg_.memory_size);
        storage_.close();
    }

    if (recreate) {
        recreate_storage();
    } else {
        storage_.open(cfg_.storage_file.c_str(), std::ios::in | std::ios::out | std::ios::binary);
        load_page_status();
    }
}

void FlashCore::recreate_storage() {
    storage_.open(cfg_.storage_file.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
    if (!storage_) {
        throw std::runtime_error("failed to create BY25Q storage file");
    }

    std::vector<uint8_t> erase_chunk(4096, 0xFF);
    uint32_t remaining = cfg_.memory_size;
    while (remaining > 0) {
        uint32_t n = std::min<uint32_t>(remaining, static_cast<uint32_t>(erase_chunk.size()));
        storage_.write(reinterpret_cast<const char*>(erase_chunk.data()), n);
        remaining -= n;
    }
    storage_.close();

    storage_.open(cfg_.storage_file.c_str(), std::ios::in | std::ios::out | std::ios::binary);
    if (!storage_) {
        throw std::runtime_error("failed to reopen BY25Q storage file");
    }
    for (std::size_t i = 0; i < chip_.pages.size(); ++i) {
        chip_.pages[i].status = FREE;
        chip_.pages[i].program_count = 0;
    }
}

void FlashCore::load_page_status() {
    std::vector<uint8_t> page(cfg_.page_size, 0xFF);
    for (uint32_t i = 0; i < cfg_.total_pages; ++i) {
        storage_.seekg(static_cast<std::streamoff>(i) * cfg_.page_size);
        storage_.read(reinterpret_cast<char*>(page.data()), page.size());
        bool erased = std::all_of(page.begin(), page.end(), [](uint8_t v) { return v == 0xFF; });
        chip_.pages[i].status = erased ? FREE : VALID;
    }
    storage_.clear();
}

uint32_t FlashCore::normalize_addr(uint32_t addr) const {
    if (cfg_.wrap_address) return addr % cfg_.memory_size;
    return addr;
}

uint32_t FlashCore::align_down(uint32_t addr, uint32_t size) const {
    return addr - (addr % size);
}

bool FlashCore::range_valid(uint32_t addr, uint32_t len) const {
    if (len == 0) return addr < cfg_.memory_size;
    if (addr >= cfg_.memory_size) return false;
    return len <= cfg_.memory_size - addr;
}

bool FlashCore::range_overlaps(uint32_t a, uint32_t len, const Range& r) const {
    uint32_t b = a + len;
    return a < r.second && b > r.first;
}

std::vector<FlashCore::Range> FlashCore::protected_ranges() const {
    const uint32_t m = cfg_.memory_size;
    const uint8_t bp = static_cast<uint8_t>((sr1_ & SR1_BP_MASK) >> 2);
    const bool cmp = (sr2_ & SR2_CMP) != 0;
    std::vector<Range> base;

    const uint32_t k4 = 4u * 1024u;
    const uint32_t k8 = 8u * 1024u;
    const uint32_t k16 = 16u * 1024u;
    const uint32_t k32 = 32u * 1024u;
    const uint32_t k128 = 128u * 1024u;
    const uint32_t k256 = 256u * 1024u;
    const uint32_t k512 = 512u * 1024u;
    const uint32_t m1 = 1024u * 1024u;
    const uint32_t m2 = 2u * 1024u * 1024u;
    const uint32_t m4 = 4u * 1024u * 1024u;

    auto upper = [&](uint32_t n) { base.push_back(Range(m - n, m)); };
    auto lower = [&](uint32_t n) { base.push_back(Range(0, n)); };
    auto all = [&]() { base.push_back(Range(0, m)); };

    if ((bp & 0x07) == 0x07) {
        all();
    } else {
        switch (bp) {
            case 0x00: break;
            case 0x01: upper(k128); break;
            case 0x02: upper(k256); break;
            case 0x03: upper(k512); break;
            case 0x04: upper(m1); break;
            case 0x05: upper(m2); break;
            case 0x06: upper(m4); break;
            case 0x09: lower(k128); break;
            case 0x0A: lower(k256); break;
            case 0x0B: lower(k512); break;
            case 0x0C: lower(m1); break;
            case 0x0D: lower(m2); break;
            case 0x0E: lower(m4); break;
            case 0x11: upper(k4); break;
            case 0x12: upper(k8); break;
            case 0x13: upper(k16); break;
            case 0x14:
            case 0x15:
            case 0x16: upper(k32); break;
            case 0x19: lower(k4); break;
            case 0x1A: lower(k8); break;
            case 0x1B: lower(k16); break;
            case 0x1C:
            case 0x1D:
            case 0x1E: lower(k32); break;
            default: break;
        }
    }

    if (!cmp) return base;
    if (base.empty()) return std::vector<Range>(1, Range(0, m));

    std::sort(base.begin(), base.end());
    std::vector<Range> out;
    uint32_t cursor = 0;
    for (std::size_t i = 0; i < base.size(); ++i) {
        if (cursor < base[i].first) out.push_back(Range(cursor, base[i].first));
        cursor = std::max(cursor, base[i].second);
    }
    if (cursor < m) out.push_back(Range(cursor, m));
    return out;
}

bool FlashCore::is_range_protected(uint32_t addr, uint32_t len) const {
    std::vector<Range> ranges = protected_ranges();
    for (std::size_t i = 0; i < ranges.size(); ++i) {
        if (range_overlaps(addr, len, ranges[i])) return true;
    }
    return false;
}

bool FlashCore::status_register_locked() const {
    const bool srp0 = (sr1_ & SR1_SRP0) != 0;
    const bool srp1 = (sr2_ & SR2_SRP1) != 0;
    if (srp1) return true;
    if (srp0 && wp_low_ && !qe_enabled()) return true;
    return false;
}

bool FlashCore::is_wip() const { return (sr1_ & SR1_WIP) != 0; }
bool FlashCore::is_wel() const { return (sr1_ & SR1_WEL) != 0; }
bool FlashCore::qe_enabled() const { return (sr2_ & SR2_QE) != 0; }

void FlashCore::set_wip(bool value) {
    if (value) sr1_ |= SR1_WIP;
    else sr1_ &= static_cast<uint8_t>(~SR1_WIP);
    chip_.busy = value;
    chip_.state = deep_power_down_ ? STATE_DEEP_POWER_DOWN : (value ? STATE_BUSY : STATE_IDLE);
}

void FlashCore::set_wel(bool value) {
    if (value) sr1_ |= SR1_WEL;
    else sr1_ &= static_cast<uint8_t>(~SR1_WEL);
}

void FlashCore::set_sus(EventType type, bool value) {
    uint8_t bit = is_erase_type(type) ? SR2_SUS1 : SR2_SUS2;
    if (value) sr2_ |= bit;
    else sr2_ &= static_cast<uint8_t>(~bit);
}

void FlashCore::advance_time(double us) {
    if (us > 0) now_us_ += us;
    chip_.current_time = now_us_;
    complete_pending_if_ready();
}

double FlashCore::clocks_to_us(double clocks, double freq_mhz) const {
    if (freq_mhz <= 0.0) return 0.0;
    return clocks / freq_mhz;
}

double FlashCore::read_bus_time(EventType type, uint32_t len) const {
    double clocks = 8.0 + 24.0 + len * 8.0;
    double freq = cfg_.f_c_mhz;
    switch (type) {
        case READ_DATA:
            freq = cfg_.f_r_mhz;
            break;
        case FAST_READ:
        case READ_SECURITY_REGISTER:
        case READ_SFDP:
            clocks += 8.0;
            break;
        case DUAL_OUTPUT_FAST_READ:
            clocks = 8.0 + 24.0 + 8.0 + len * 4.0;
            break;
        case DUAL_IO_FAST_READ:
            clocks = 8.0 + (24.0 + 8.0) / 2.0 + len * 4.0;
            break;
        case QUAD_OUTPUT_FAST_READ:
            clocks = 8.0 + 24.0 + 8.0 + len * 2.0;
            break;
        case QUAD_IO_FAST_READ:
            clocks = 8.0 + (24.0 + 8.0) / 4.0 + 4.0 + len * 2.0;
            break;
        case QUAD_IO_WORD_FAST_READ:
            clocks = 8.0 + (24.0 + 8.0) / 4.0 + 2.0 + len * 2.0;
            break;
        default:
            break;
    }
    return clocks_to_us(clocks, freq) + cfg_.t_shsl_us;
}

double FlashCore::program_bus_time(EventType type, uint32_t len) const {
    double clocks = 8.0 + 24.0 + len * 8.0;
    if (type == QUAD_PAGE_PROGRAM) clocks = 8.0 + 24.0 + len * 2.0;
    return clocks_to_us(clocks, cfg_.f_c_mhz) + cfg_.t_shsl_us;
}

double FlashCore::internal_time(EventType type, uint32_t len) const {
    (void)len;
    switch (type) {
        case WRITE_STATUS_1:
        case WRITE_STATUS_2:
        case WRITE_STATUS_3:
            return cfg_.use_max_time ? cfg_.t_w_max_us : cfg_.t_w_us;
        case PAGE_PROGRAM:
        case QUAD_PAGE_PROGRAM:
        case FAST_PAGE_PROGRAM:
        case PROGRAM_SECURITY_REGISTER:
            return cfg_.use_max_time ? cfg_.t_pp_max_us : cfg_.t_pp_us;
        case SECTOR_ERASE:
        case ERASE_SECURITY_REGISTER:
            return cfg_.use_max_time ? cfg_.t_se_max_us : cfg_.t_se_us;
        case BLOCK_ERASE_32K:
            return cfg_.use_max_time ? cfg_.t_be32_max_us : cfg_.t_be32_us;
        case BLOCK_ERASE_64K:
            return cfg_.use_max_time ? cfg_.t_be64_max_us : cfg_.t_be64_us;
        case CHIP_ERASE:
            return cfg_.use_max_time ? cfg_.t_ce_max_us : cfg_.t_ce_us;
        default:
            return 0.0;
    }
}

void FlashCore::fill_repeating(uint8_t* buf, int len, uint8_t value) {
    if (buf == nullptr || len <= 0) return;
    std::fill(buf, buf + len, value);
}

void FlashCore::fill_read_buffer(uint8_t* buf, int len, uint32_t addr, EventType type) {
    if (buf == nullptr || len <= 0) return;
    addr = normalize_addr(addr);

    const bool wrap_enabled =
        (type == QUAD_IO_FAST_READ || type == QUAD_IO_WORD_FAST_READ) &&
        ((wrap_bits_ & 0x10) == 0);

    if (!wrap_enabled) {
        for (int i = 0; i < len; ++i) {
            uint32_t a = addr + static_cast<uint32_t>(i);
            if (cfg_.wrap_address) a %= cfg_.memory_size;
            if (a >= cfg_.memory_size) {
                buf[i] = 0xFF;
                continue;
            }
            storage_.seekg(a);
            storage_.read(reinterpret_cast<char*>(&buf[i]), 1);
        }
        storage_.clear();
        return;
    }

    uint32_t wrap_len = 8;
    switch ((wrap_bits_ >> 5) & 0x03) {
        case 0: wrap_len = 8; break;
        case 1: wrap_len = 16; break;
        case 2: wrap_len = 32; break;
        case 3: wrap_len = 64; break;
    }
    const uint32_t page_base = addr - (addr % cfg_.page_size);
    const uint32_t offset = addr % cfg_.page_size;
    const uint32_t section = (offset / wrap_len) * wrap_len;
    for (int i = 0; i < len; ++i) {
        uint32_t inner = section + ((offset - section + static_cast<uint32_t>(i)) % wrap_len);
        uint32_t a = normalize_addr(page_base + inner);
        storage_.seekg(a);
        storage_.read(reinterpret_cast<char*>(&buf[i]), 1);
    }
    storage_.clear();
}

void FlashCore::read_status(FlashEvent& event, uint8_t value) {
    fill_repeating(event.getBuf(), event.getLen(), value);
    advance_time(read_bus_time(event.getType(), std::max(1, event.getLen())));
    std::cout << "[状态] " << FlashEvent::name(event.getType())
              << " = 0x" << std::hex << static_cast<int>(value) << std::dec << "\n";
    std::cout << "[时间] 状态读取完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::read_id(FlashEvent& event, bool dual_or_quad) {
    (void)dual_or_quad;
    uint8_t* buf = event.getBuf();
    if (buf == nullptr || event.getLen() <= 0) return;
    bool device_first = (event.getAddr() & 1u) != 0;
    for (int i = 0; i < event.getLen(); ++i) {
        bool even = (i % 2) == 0;
        buf[i] = (even == device_first) ? DEVICE_ID : MANUFACTURER_ID;
    }
    advance_time(read_bus_time(event.getType(), event.getLen()));
    print_data_hex("[数据] BY25Q制造商/设备ID", event.getBuf(), event.getLen());
    std::cout << "[硬件(BY25Q)] 制造商/设备ID读取完成\n";
    std::cout << "[时间] 读取操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::read_jedec(FlashEvent& event) {
    uint8_t ids[3] = {MANUFACTURER_ID, MEMORY_TYPE_ID, CAPACITY_ID};
    uint8_t* buf = event.getBuf();
    if (buf != nullptr) {
        for (int i = 0; i < event.getLen(); ++i) buf[i] = ids[i % 3];
    }
    advance_time(read_bus_time(event.getType(), std::max(1, event.getLen())));
    print_data_hex("[数据] BY25Q JEDEC ID", event.getBuf(), event.getLen());
    std::cout << "[硬件(BY25Q)] JEDEC ID读取完成\n";
    std::cout << "[时间] 读取操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::read_unique_id(FlashEvent& event) {
    uint8_t* buf = event.getBuf();
    if (buf != nullptr) {
        for (int i = 0; i < event.getLen(); ++i) buf[i] = unique_id_[i % unique_id_.size()];
    }
    advance_time(read_bus_time(event.getType(), std::max(1, event.getLen())) + clocks_to_us(32, cfg_.f_c_mhz));
    print_data_hex("[数据] BY25Q Unique ID", event.getBuf(), event.getLen());
    std::cout << "[硬件(BY25Q)] Unique ID读取完成\n";
    std::cout << "[时间] 读取操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::read_sfdp(FlashEvent& event) {
    std::vector<uint8_t> sfdp(256, 0xFF);
    sfdp[0] = 'S';
    sfdp[1] = 'F';
    sfdp[2] = 'D';
    sfdp[3] = 'P';
    sfdp[4] = 0x06;
    sfdp[5] = 0x01;
    sfdp[8] = 0x00;
    sfdp[9] = 0x01;
    sfdp[10] = 0x00;
    sfdp[11] = 0xFF;

    uint8_t* buf = event.getBuf();
    if (buf != nullptr) {
        uint32_t offset = event.getAddr() & 0xFFu;
        for (int i = 0; i < event.getLen(); ++i) buf[i] = sfdp[(offset + i) & 0xFFu];
    }
    advance_time(read_bus_time(event.getType(), std::max(1, event.getLen())));
    print_data_hex("[数据] BY25Q SFDP读取内容", event.getBuf(), event.getLen());
    std::cout << "[硬件(BY25Q)] SFDP读取完成\n";
    std::cout << "[时间] 读取操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::read_security(FlashEvent& event) {
    uint8_t* buf = event.getBuf();
    if (buf == nullptr || event.getLen() <= 0) return;
    int idx = decode_security_index(event.getAddr());
    if (idx < 0) {
        fill_repeating(buf, event.getLen(), 0xFF);
    } else {
        uint32_t offset = event.getAddr() & 0xFFu;
        for (int i = 0; i < event.getLen(); ++i) {
            buf[i] = security_[idx][(offset + i) & 0xFFu];
        }
    }
    advance_time(read_bus_time(event.getType(), event.getLen()));
    print_data_hex("[数据] BY25Q安全寄存器读取内容", event.getBuf(), event.getLen());
    std::cout << "[硬件(BY25Q)] 读取Security Register：Index=" << (idx + 1) << "\n";
    std::cout << "[时间] 读取操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

bool FlashCore::require_wel(const char* op) {
    if (is_wel()) return true;
    std::cout << "[错误] BY25Q执行失败：" << op << " 需要先执行Write Enable，当前WEL=0\n";
    return false;
}

bool FlashCore::require_qe(const char* op) {
    if (qe_enabled()) return true;
    std::cout << "[错误] BY25Q执行失败：" << op << " 需要QE=1\n";
    return false;
}

void FlashCore::start_pending(EventType type,
                              uint32_t addr,
                              uint32_t size,
                              const std::vector<uint8_t>& data,
                              const std::vector<uint8_t>& valid,
                              double internal_us,
                              int status_index,
                              uint8_t status_value,
                              int security_index) {
    pending_.active = true;
    pending_.suspended = false;
    pending_.type = type;
    pending_.addr = addr;
    pending_.size = size;
    pending_.data = data;
    pending_.valid = valid;
    pending_.status_index = status_index;
    pending_.status_value = status_value;
    pending_.security_index = security_index;
    pending_.remaining_time = internal_us;
    pending_.complete_time = now_us_ + internal_us;
    set_wip(true);

    if (cfg_.auto_complete) {
        advance_time(internal_us);
    }
}

void FlashCore::complete_pending_if_ready() {
    if (!pending_.active || pending_.suspended) return;
    if (now_us_ + 1e-9 < pending_.complete_time) return;
    complete_pending_operation();
}

void FlashCore::complete_pending_operation() {
    if (!pending_.active) return;
    switch (pending_.type) {
        case PAGE_PROGRAM:
        case QUAD_PAGE_PROGRAM:
        case FAST_PAGE_PROGRAM:
            apply_program();
            break;
        case SECTOR_ERASE:
        case BLOCK_ERASE_32K:
        case BLOCK_ERASE_64K:
        case CHIP_ERASE:
            apply_erase(pending_.addr, pending_.size);
            break;
        case WRITE_STATUS_1:
        case WRITE_STATUS_2:
        case WRITE_STATUS_3:
            apply_write_status();
            break;
        case PROGRAM_SECURITY_REGISTER:
            apply_security_program();
            break;
        case ERASE_SECURITY_REGISTER:
            apply_security_erase();
            break;
        default:
            break;
    }
    pending_ = PendingOperation();
    set_wel(false);
    set_wip(false);
}

void FlashCore::apply_program() {
    std::vector<uint8_t> page(cfg_.page_size, 0xFF);
    storage_.seekg(pending_.addr);
    storage_.read(reinterpret_cast<char*>(page.data()), page.size());
    storage_.clear();

    for (uint32_t i = 0; i < cfg_.page_size && i < pending_.valid.size(); ++i) {
        if (pending_.valid[i]) page[i] = static_cast<uint8_t>(page[i] & pending_.data[i]);
    }

    storage_.seekp(pending_.addr);
    storage_.write(reinterpret_cast<const char*>(page.data()), page.size());
    storage_.flush();
    storage_.clear();

    Page& meta = chip_.page_for_addr(pending_.addr);
    meta.status = std::all_of(page.begin(), page.end(), [](uint8_t v) { return v == 0xFF; }) ? FREE : VALID;
    ++meta.program_count;

    print_data_hex("[数据] BY25Q写入内容", pending_.data.data(), static_cast<int>(pending_.size));
    std::cout << "[硬件(BY25Q)] 写入Page数据到" << cfg_.storage_file << "：";
    print_location(pending_.addr, cfg_);
    std::cout << "\n";
    std::cout << "[时间] 写入操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::apply_erase(uint32_t addr, uint32_t size) {
    std::vector<uint8_t> chunk(4096, 0xFF);
    uint32_t remaining = size;
    uint32_t cursor = addr;
    while (remaining > 0) {
        uint32_t n = std::min<uint32_t>(remaining, static_cast<uint32_t>(chunk.size()));
        storage_.seekp(cursor);
        storage_.write(reinterpret_cast<const char*>(chunk.data()), n);
        cursor += n;
        remaining -= n;
    }
    storage_.flush();
    storage_.clear();

    uint32_t first_page = addr / cfg_.page_size;
    uint32_t page_count = size / cfg_.page_size;
    for (uint32_t i = 0; i < page_count; ++i) {
        chip_.pages[first_page + i].status = FREE;
        chip_.pages[first_page + i].program_count = 0;
    }

    std::cout << "[硬件(BY25Q)] " << erase_name(pending_.type) << "完成：";
    print_location(addr, cfg_);
    std::cout << ", Size=" << size << " bytes\n";
    std::cout << "[时间] 擦除操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::apply_write_status() {
    if (pending_.status_index == 1) {
        sr1_ = static_cast<uint8_t>((sr1_ & 0x03u) | (pending_.status_value & 0xFCu));
    } else if (pending_.status_index == 2) {
        const uint8_t lb_mask = SR2_LB1 | SR2_LB2 | SR2_LB3;
        uint8_t lb = static_cast<uint8_t>((sr2_ | pending_.status_value) & lb_mask);
        uint8_t sus = static_cast<uint8_t>(sr2_ & (SR2_SUS1 | SR2_SUS2));
        uint8_t writable = static_cast<uint8_t>(pending_.status_value & (SR2_SRP1 | SR2_QE | SR2_CMP));
        sr2_ = static_cast<uint8_t>(sus | lb | writable);
    } else if (pending_.status_index == 3) {
        sr3_ = static_cast<uint8_t>(pending_.status_value & 0x60u);
    }
    volatile_status_enable_ = false;
    std::cout << "[硬件(BY25Q)] 写状态寄存器完成：SR1=0x"
              << std::hex << static_cast<int>(sr1_)
              << ", SR2=0x" << static_cast<int>(sr2_)
              << ", SR3=0x" << static_cast<int>(sr3_)
              << std::dec << "\n";
    std::cout << "[时间] 写状态寄存器完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::apply_security_program() {
    if (pending_.security_index < 0 || pending_.security_index >= 3) return;
    std::vector<uint8_t>& reg = security_[pending_.security_index];
    for (std::size_t i = 0; i < pending_.valid.size(); ++i) {
        if (pending_.valid[i]) reg[i] = static_cast<uint8_t>(reg[i] & pending_.data[i]);
    }
    print_data_hex("[数据] BY25Q安全寄存器写入内容", pending_.data.data(), static_cast<int>(pending_.size));
    std::cout << "[硬件(BY25Q)] Program Security Register完成：Index="
              << (pending_.security_index + 1) << "\n";
    std::cout << "[时间] 写入操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::apply_security_erase() {
    if (pending_.security_index < 0 || pending_.security_index >= 3) return;
    std::fill(security_[pending_.security_index].begin(), security_[pending_.security_index].end(), 0xFF);
    std::cout << "[硬件(BY25Q)] Erase Security Register完成：Index="
              << (pending_.security_index + 1) << "\n";
    std::cout << "[时间] 擦除操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

int FlashCore::decode_security_index(uint32_t addr) const {
    uint32_t high = (addr >> 8) & 0xFFu;
    if (high == 0x10) return 0;
    if (high == 0x20) return 1;
    if (high == 0x30) return 2;
    return -1;
}

bool FlashCore::security_locked(int index) const {
    if (index == 0) return (sr2_ & SR2_LB1) != 0;
    if (index == 1) return (sr2_ & SR2_LB2) != 0;
    if (index == 2) return (sr2_ & SR2_LB3) != 0;
    return true;
}

void FlashCore::reset_device(bool from_command) {
    (void)from_command;
    pending_ = PendingOperation();
    set_wip(false);
    set_wel(false);
    sr2_ &= static_cast<uint8_t>(~(SR2_SUS1 | SR2_SUS2));
    volatile_status_enable_ = false;
    reset_enable_ = false;
    wrap_bits_ = 0x10;
    deep_power_down_ = false;
    chip_.state = STATE_IDLE;
    advance_time(cfg_.t_reset_us);
}

void FlashCore::execute_write_enable() {
    set_wel(true);
    advance_time(clocks_to_us(8, cfg_.f_c_mhz) + cfg_.t_shsl_us);
    std::cout << "[控制(BY25Q)] Write Enable完成：WEL=1\n";
}

void FlashCore::execute_write_disable() {
    set_wel(false);
    volatile_status_enable_ = false;
    advance_time(clocks_to_us(8, cfg_.f_c_mhz) + cfg_.t_shsl_us);
    std::cout << "[控制(BY25Q)] Write Disable完成：WEL=0\n";
}

void FlashCore::execute_write_status(FlashEvent& event, int index) {
    const uint8_t* buf = event.getBuf();
    if (buf == nullptr || event.getLen() < 1) {
        std::cout << "[错误] BY25Q写状态寄存器失败：无数据字节\n";
        return;
    }
    if (!is_wel() && !volatile_status_enable_) {
        std::cout << "[错误] BY25Q写状态寄存器失败：WEL=0且未启用易失性写状态\n";
        return;
    }
    if (status_register_locked()) {
        std::cout << "[错误] BY25Q写状态寄存器失败：状态寄存器受保护\n";
        return;
    }

    advance_time(program_bus_time(event.getType(), 1));
    if (volatile_status_enable_ && !is_wel()) {
        pending_.status_index = index;
        pending_.status_value = buf[0];
        apply_write_status();
        return;
    }
    start_pending(event.getType(), 0, 0, std::vector<uint8_t>(), std::vector<uint8_t>(),
                  internal_time(event.getType(), 1), index, buf[0], -1);
}

void FlashCore::execute_set_burst_with_wrap(FlashEvent& event) {
    const uint8_t* buf = event.getBuf();
    if (buf != nullptr && event.getLen() > 0) wrap_bits_ = static_cast<uint8_t>(buf[0] & 0x70u);
    advance_time(clocks_to_us(8 + 24 + 8, cfg_.f_c_mhz) + cfg_.t_shsl_us);
}

void FlashCore::execute_read(FlashEvent& event) {
    if ((event.getType() == QUAD_OUTPUT_FAST_READ ||
         event.getType() == QUAD_IO_FAST_READ ||
         event.getType() == QUAD_IO_WORD_FAST_READ) && !require_qe(FlashEvent::name(event.getType()))) {
        return;
    }
    if (event.getType() == QUAD_IO_WORD_FAST_READ && (event.getAddr() & 1u)) {
        std::cout << "[错误] BY25Q读取失败：QUAD_IO_WORD_FAST_READ要求A0=0\n";
        return;
    }
    if (!cfg_.wrap_address && !range_valid(event.getAddr(), static_cast<uint32_t>(event.getLen()))) {
        std::cout << "[错误] BY25Q读取失败：地址越界\n";
        return;
    }
    fill_read_buffer(event.getBuf(), event.getLen(), event.getAddr(), event.getType());
    advance_time(read_bus_time(event.getType(), std::max(1, event.getLen())));
    print_data_hex("[数据] BY25Q读取内容", event.getBuf(), event.getLen());
    std::cout << "[硬件(BY25Q)] 读取Page数据：";
    print_location(normalize_addr(event.getAddr()), cfg_);
    std::cout << "\n";
    std::cout << "[时间] 读取操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::execute_program(FlashEvent& event) {
    if (!require_wel(FlashEvent::name(event.getType()))) return;
    if (event.getType() == QUAD_PAGE_PROGRAM && !require_qe("QUAD_PAGE_PROGRAM")) return;
    const uint8_t* buf = event.getBuf();
    if (buf == nullptr || event.getLen() <= 0) {
        std::cout << "[错误] BY25Q写失败：无数据字节\n";
        return;
    }

    uint32_t addr = normalize_addr(event.getAddr());
    uint32_t page_base = addr - (addr % cfg_.page_size);
    if (is_range_protected(page_base, cfg_.page_size)) {
        std::cout << "[错误] BY25Q写失败：Page受保护 | ";
        print_location(page_base, cfg_);
        std::cout << "\n";
        return;
    }

    std::vector<uint8_t> data(cfg_.page_size, 0xFF);
    std::vector<uint8_t> valid(cfg_.page_size, 0);
    uint32_t offset = addr % cfg_.page_size;
    for (int i = 0; i < event.getLen(); ++i) {
        uint32_t at = (offset + static_cast<uint32_t>(i)) % cfg_.page_size;
        data[at] = buf[i];
        valid[at] = 1;
    }

    advance_time(program_bus_time(event.getType(), static_cast<uint32_t>(event.getLen())));
    start_pending(event.getType(), page_base, cfg_.page_size, data, valid,
                  internal_time(event.getType(), static_cast<uint32_t>(event.getLen())));
}

void FlashCore::execute_erase(FlashEvent& event) {
    if (!require_wel(FlashEvent::name(event.getType()))) return;

    uint32_t addr = normalize_addr(event.getAddr());
    uint32_t size = cfg_.sector_size;
    if (event.getType() == BLOCK_ERASE_32K) size = cfg_.block32_size;
    else if (event.getType() == BLOCK_ERASE_64K) size = cfg_.block64_size;
    else if (event.getType() == CHIP_ERASE) {
        addr = 0;
        size = cfg_.memory_size;
    }
    addr = align_down(addr, size);

    if (!range_valid(addr, size)) {
        std::cout << "[错误] BY25Q擦除失败：地址越界\n";
        return;
    }
    if (is_range_protected(addr, size)) {
        std::cout << "[错误] BY25Q擦除失败：目标区域受保护 | ";
        print_location(addr, cfg_);
        std::cout << "\n";
        return;
    }

    advance_time(clocks_to_us(event.getType() == CHIP_ERASE ? 8 : 32, cfg_.f_c_mhz) + cfg_.t_shsl_us);
    start_pending(event.getType(), addr, size, std::vector<uint8_t>(), std::vector<uint8_t>(),
                  internal_time(event.getType(), size));
}

void FlashCore::execute_suspend() {
    if (!pending_.active || pending_.suspended || pending_.type == CHIP_ERASE ||
        (!is_program_type(pending_.type) && !is_erase_type(pending_.type))) {
        std::cout << "[信息] BY25Q挂起指令被忽略：当前没有可挂起的Program/Erase操作\n";
        return;
    }
    advance_time(cfg_.t_sus_us);
    pending_.remaining_time = std::max(0.0, pending_.complete_time - now_us_);
    pending_.suspended = true;
    set_sus(pending_.type, true);
    set_wip(false);
    std::cout << "[控制(BY25Q)] Program/Erase Suspend完成\n";
    std::cout << "[时间] 挂起操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::execute_resume() {
    if (!pending_.active || !pending_.suspended || is_wip()) {
        std::cout << "[信息] BY25Q恢复指令被忽略：SUS=0或WIP=1\n";
        return;
    }
    set_sus(pending_.type, false);
    pending_.suspended = false;
    pending_.complete_time = now_us_ + pending_.remaining_time;
    set_wip(true);
    advance_time(clocks_to_us(8, cfg_.f_c_mhz) + cfg_.t_shsl_us);
    std::cout << "[控制(BY25Q)] Program/Erase Resume完成\n";
}

void FlashCore::execute_deep_power_down() {
    if (is_wip()) {
        std::cout << "[信息] BY25Q Deep Power-Down被忽略：内部操作进行中\n";
        return;
    }
    advance_time(clocks_to_us(8, cfg_.f_c_mhz) + cfg_.t_dp_us);
    deep_power_down_ = true;
    chip_.state = STATE_DEEP_POWER_DOWN;
    std::cout << "[控制(BY25Q)] 进入Deep Power-Down模式\n";
    std::cout << "[时间] 掉电操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::execute_release_power_down(FlashEvent& event) {
    if (event.getBuf() != nullptr && event.getLen() > 0) {
        fill_repeating(event.getBuf(), event.getLen(), DEVICE_ID);
    }
    advance_time((event.getBuf() != nullptr && event.getLen() > 0) ? cfg_.t_res2_us : cfg_.t_res1_us);
    deep_power_down_ = false;
    chip_.state = STATE_IDLE;
    std::cout << "[控制(BY25Q)] 退出Deep Power-Down模式\n";
    std::cout << "[时间] 唤醒操作完成，当前时间：" << time_us(now_us_) << "us\n";
}

void FlashCore::execute_enable_reset() {
    reset_enable_ = true;
    advance_time(clocks_to_us(8, cfg_.f_c_mhz) + cfg_.t_shsl_us);
    std::cout << "[控制(BY25Q)] Enable Reset完成\n";
}

void FlashCore::execute_reset() {
    if (!reset_enable_) {
        std::cout << "[信息] BY25Q Reset被忽略：缺少Enable Reset\n";
        return;
    }
    reset_device(true);
    std::cout << "[控制(BY25Q)] 软件复位完成\n";
}

void FlashCore::execute_wait(FlashEvent& event) {
    advance_time(event.getWaitUs());
}

void FlashCore::execute(FlashEvent& event) {
    complete_pending_if_ready();

    const EventType type = event.getType();

    if (reset_enable_ && type != RESET_DEVICE && type != ENABLE_RESET) {
        reset_enable_ = false;
    }

    if (deep_power_down_ && type != RELEASE_POWER_DOWN && type != READ_DEVICE_ID) {
        std::cout << "[信息] BY25Q处于Deep Power-Down，忽略指令："
                  << FlashEvent::name(type) << "\n";
        return;
    }

    if (is_wip() && !is_status_read(type) && type != WAIT && type != PROGRAM_ERASE_SUSPEND) {
        std::cout << "[信息] BY25Q正忙(WIP=1)，拒绝指令："
                  << FlashEvent::name(type) << "\n";
        return;
    }

    switch (type) {
        case WRITE_ENABLE: execute_write_enable(); break;
        case WRITE_DISABLE: execute_write_disable(); break;
        case READ_STATUS_1: read_status(event, sr1_); break;
        case READ_STATUS_2: read_status(event, sr2_); break;
        case READ_STATUS_3: read_status(event, sr3_); break;
        case WRITE_STATUS_1: execute_write_status(event, 1); break;
        case WRITE_STATUS_2: execute_write_status(event, 2); break;
        case WRITE_STATUS_3: execute_write_status(event, 3); break;
        case WRITE_ENABLE_VOLATILE_STATUS:
            volatile_status_enable_ = true;
            advance_time(clocks_to_us(8, cfg_.f_c_mhz) + cfg_.t_shsl_us);
            break;
        case READ_DATA:
        case FAST_READ:
        case DUAL_OUTPUT_FAST_READ:
        case DUAL_IO_FAST_READ:
        case QUAD_OUTPUT_FAST_READ:
        case QUAD_IO_FAST_READ:
        case QUAD_IO_WORD_FAST_READ:
            execute_read(event);
            break;
        case SET_BURST_WITH_WRAP: execute_set_burst_with_wrap(event); break;
        case PAGE_PROGRAM:
        case QUAD_PAGE_PROGRAM:
        case FAST_PAGE_PROGRAM:
            execute_program(event);
            break;
        case SECTOR_ERASE:
        case BLOCK_ERASE_32K:
        case BLOCK_ERASE_64K:
        case CHIP_ERASE:
            execute_erase(event);
            break;
        case PROGRAM_ERASE_SUSPEND: execute_suspend(); break;
        case PROGRAM_ERASE_RESUME: execute_resume(); break;
        case DEEP_POWER_DOWN_CMD: execute_deep_power_down(); break;
        case RELEASE_POWER_DOWN:
        case READ_DEVICE_ID:
            execute_release_power_down(event);
            break;
        case READ_MANUFACTURER_DEVICE_ID: read_id(event, false); break;
        case READ_MANUFACTURER_DEVICE_ID_DUAL: read_id(event, true); break;
        case READ_MANUFACTURER_DEVICE_ID_QUAD:
            if (require_qe("READ_MANUFACTURER_DEVICE_ID_QUAD")) read_id(event, true);
            break;
        case READ_JEDEC_ID: read_jedec(event); break;
        case READ_UNIQUE_ID: read_unique_id(event); break;
        case READ_SECURITY_REGISTER: read_security(event); break;
        case ERASE_SECURITY_REGISTER: {
            if (!require_wel("ERASE_SECURITY_REGISTER")) break;
            int idx = decode_security_index(event.getAddr());
            if (idx < 0 || security_locked(idx)) {
                std::cerr << "[BY25Q] ERASE_SECURITY_REGISTER ignored: invalid or locked register\n";
                break;
            }
            advance_time(clocks_to_us(32, cfg_.f_c_mhz) + cfg_.t_shsl_us);
            start_pending(type, 0, 256, std::vector<uint8_t>(), std::vector<uint8_t>(),
                          internal_time(type, 256), -1, 0, idx);
            break;
        }
        case PROGRAM_SECURITY_REGISTER: {
            if (!require_wel("PROGRAM_SECURITY_REGISTER")) break;
            const uint8_t* buf = event.getBuf();
            int idx = decode_security_index(event.getAddr());
            if (buf == nullptr || event.getLen() <= 0 || idx < 0 || security_locked(idx)) {
                std::cerr << "[BY25Q] PROGRAM_SECURITY_REGISTER ignored: invalid, empty, or locked\n";
                break;
            }
            std::vector<uint8_t> data(256, 0xFF);
            std::vector<uint8_t> valid(256, 0);
            uint32_t offset = event.getAddr() & 0xFFu;
            for (int i = 0; i < event.getLen(); ++i) {
                uint32_t at = (offset + static_cast<uint32_t>(i)) & 0xFFu;
                data[at] = buf[i];
                valid[at] = 1;
            }
            advance_time(program_bus_time(type, static_cast<uint32_t>(event.getLen())));
            start_pending(type, 0, 256, data, valid, internal_time(type, event.getLen()), -1, 0, idx);
            break;
        }
        case READ_SFDP: read_sfdp(event); break;
        case ENABLE_RESET: execute_enable_reset(); break;
        case RESET_DEVICE: execute_reset(); break;
        case WAIT: execute_wait(event); break;
        default: break;
    }
}
