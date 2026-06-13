#include "flash_test.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

double tpp(const FlashConfig& cfg) {
    return cfg.use_max_time ? cfg.t_pp_max_us : cfg.t_pp_us;
}

double tse(const FlashConfig& cfg) {
    return cfg.use_max_time ? cfg.t_se_max_us : cfg.t_se_us;
}

double tw(const FlashConfig& cfg) {
    return cfg.use_max_time ? cfg.t_w_max_us : cfg.t_w_us;
}

void print_bytes(const char* title, const uint8_t* data, int len) {
    std::cout << title << ":\n";
    for (int i = 0; i < len; ++i) {
        std::printf("%02X ", data[i]);
        if ((i + 1) % 16 == 0) std::printf("\n");
    }
    if (len % 16 != 0) std::printf("\n");
}

bool all_equal(const uint8_t* data, int len, uint8_t value) {
    for (int i = 0; i < len; ++i) {
        if (data[i] != value) return false;
    }
    return true;
}

} // namespace

bool flash_test_run(FTL& ftl, FlashCore& core, const FlashConfig& cfg) {
    (void)core;
    const uint32_t addr = 0x001200;
    const uint32_t quad_addr = 0x002000;
    const uint32_t security1 = 0x001000;

    uint8_t jedec[3] = {0};
    uint8_t status1_busy = 0;
    uint8_t status1_ready = 0;
    uint8_t status2 = 0;
    uint8_t status_after_dpd = 0xFF;
    std::vector<uint8_t> write_page(cfg.page_size, 0xAA);
    std::vector<uint8_t> read_page(cfg.page_size, 0x00);
    uint8_t rewrite[16];
    uint8_t reread[16];
    uint8_t qe_value = 0x02;
    uint8_t quad_write[32];
    uint8_t quad_read[32];
    uint8_t security_write[4] = {0xA5, 0x5A, 0x0F, 0xF0};
    uint8_t security_read[4] = {0};

    std::memset(rewrite, 0xF0, sizeof(rewrite));
    std::memset(reread, 0x00, sizeof(reread));
    std::memset(quad_write, 0x3C, sizeof(quad_write));
    std::memset(quad_read, 0x00, sizeof(quad_read));

    std::cout << "Test Addr 0x" << std::hex << addr << std::dec << "\n";

    ftl.submit(READ_JEDEC_ID, 0, jedec, sizeof(jedec));

    ftl.submit(WRITE_ENABLE);
    ftl.submit(SECTOR_ERASE, addr);
    ftl.submit(READ_STATUS_1, 0, &status1_busy, 1);
    ftl.wait(tse(cfg));
    ftl.submit(READ_STATUS_1, 0, &status1_ready, 1);

    ftl.submit(WRITE_ENABLE);
    ftl.submit(PAGE_PROGRAM, addr, write_page.data(), static_cast<int>(write_page.size()));
    ftl.wait(tpp(cfg));
    ftl.submit(READ_DATA, addr, read_page.data(), static_cast<int>(read_page.size()));

    ftl.submit(WRITE_ENABLE);
    ftl.submit(PAGE_PROGRAM, addr, rewrite, sizeof(rewrite));
    ftl.wait(tpp(cfg));
    ftl.submit(FAST_READ, addr, reread, sizeof(reread));

    ftl.submit(WRITE_ENABLE);
    ftl.submit(WRITE_STATUS_2, 0, &qe_value, 1);
    ftl.wait(tw(cfg));
    ftl.submit(READ_STATUS_2, 0, &status2, 1);

    ftl.submit(WRITE_ENABLE);
    ftl.submit(SECTOR_ERASE, quad_addr);
    ftl.wait(tse(cfg));
    ftl.submit(WRITE_ENABLE);
    ftl.submit(QUAD_PAGE_PROGRAM, quad_addr, quad_write, sizeof(quad_write));
    ftl.wait(tpp(cfg));
    ftl.submit(QUAD_OUTPUT_FAST_READ, quad_addr, quad_read, sizeof(quad_read));

    ftl.submit(WRITE_ENABLE);
    ftl.submit(ERASE_SECURITY_REGISTER, security1);
    ftl.wait(tse(cfg));
    ftl.submit(WRITE_ENABLE);
    ftl.submit(PROGRAM_SECURITY_REGISTER, security1, security_write, sizeof(security_write));
    ftl.wait(tpp(cfg));
    ftl.submit(READ_SECURITY_REGISTER, security1, security_read, sizeof(security_read));

    ftl.submit(DEEP_POWER_DOWN_CMD);
    ftl.submit(WRITE_ENABLE);
    ftl.submit(RELEASE_POWER_DOWN);
    ftl.submit(READ_STATUS_1, 0, &status_after_dpd, 1);

    ftl.run();

    bool ok = true;
    ok = ok && jedec[0] == 0x68 && jedec[1] == 0x40 && jedec[2] == 0x17;
    ok = ok && ((status1_busy & 0x01) != 0);
    ok = ok && ((status1_ready & 0x03) == 0);
    ok = ok && all_equal(read_page.data(), static_cast<int>(read_page.size()), 0xAA);
    ok = ok && all_equal(reread, sizeof(reread), static_cast<uint8_t>(0xAA & 0xF0));
    ok = ok && ((status2 & 0x02) != 0);
    ok = ok && all_equal(quad_read, sizeof(quad_read), 0x3C);
    ok = ok && std::equal(security_write, security_write + sizeof(security_write), security_read);
    ok = ok && ((status_after_dpd & 0x02) == 0);

    print_bytes("[数据] JEDEC ID校验内容", jedec, sizeof(jedec));
    print_bytes("[数据] 二次编程读取内容", reread, sizeof(reread));
    print_bytes("[数据] Quad读取校验内容", quad_read, sizeof(quad_read));
    print_bytes("[数据] Security Register 1校验内容", security_read, sizeof(security_read));
    std::cout << "[状态] busy=0x" << std::hex << static_cast<int>(status1_busy)
              << " ready=0x" << static_cast<int>(status1_ready)
              << " sr2=0x" << static_cast<int>(status2)
              << " after_dpd=0x" << static_cast<int>(status_after_dpd)
              << std::dec << "\n";
    std::cout << "Test Result: " << (ok ? "PASS" : "FAIL") << "\n";
    return ok;
}
