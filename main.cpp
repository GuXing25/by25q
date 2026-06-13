#include "config_parser.h"
#include "flash_core.h"
#include "flash_hardware.h"
#include "flash_test.h"
#include "ftl.h"

#include <fstream>
#include <iostream>

int main() {
    const std::string config_file = "by25q.conf";
    FlashConfig cfg = load_config(config_file);
    print_config(cfg, config_file);

    FlashChip chip(cfg);
    FlashCore core(chip, cfg);
    FTL ftl(core, cfg);

    bool ok = flash_test_run(ftl, core, cfg);

    std::ifstream storage(cfg.storage_file.c_str(), std::ios::binary);
    if (storage) {
        std::cout << "[OK] " << cfg.storage_file << " created!\n";
    }
    return ok ? 0 : 1;
}
