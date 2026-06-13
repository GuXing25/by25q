#ifndef CONFIG_PARSER_H
#define CONFIG_PARSER_H

#include <cstddef>
#include <cstdint>
#include <string>

// BY25Q64AS 64Mbit SPI NOR model configuration.
//
// Units:
// - sizes are bytes unless otherwise noted
// - frequencies are MHz
// - timing values are microseconds
struct FlashConfig {
    std::string chip_name;
    std::string storage_file;

    uint32_t page_size;
    uint32_t sector_size;
    uint32_t block32_size;
    uint32_t block64_size;
    uint32_t memory_size;

    uint32_t total_pages;
    uint32_t sector_count;
    uint32_t block32_count;
    uint32_t block64_count;

    double f_c_mhz;
    double f_r_mhz;
    double t_shsl_us;
    double t_vsl_us;
    double t_dp_us;
    double t_res1_us;
    double t_res2_us;
    double t_sus_us;
    double t_reset_us;

    double t_w_us;
    double t_w_max_us;
    double t_bp1_us;
    double t_bp1_max_us;
    double t_bp2_us;
    double t_bp2_max_us;
    double t_pp_us;
    double t_pp_max_us;
    double t_se_us;
    double t_se_max_us;
    double t_be32_us;
    double t_be32_max_us;
    double t_be64_us;
    double t_be64_max_us;
    double t_ce_us;
    double t_ce_max_us;

    int use_max_time;
    int auto_complete;
    int wrap_address;
    int reset_storage_on_start;

    FlashConfig();
    void derive();

    std::size_t total_size() const;
};

FlashConfig load_config(const std::string& filename);
void print_config(const FlashConfig& cfg, const std::string& filename);

#endif
