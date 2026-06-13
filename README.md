# BY25Q64AS SPI NOR Flash Model

这是一个基于 BY25Q64AS 数据手册整理出的 C++ 软件行为模型。代码结构沿用当前目录下几个 Flash 项目的分层框架：

```text
config_parser -> flash_hardware -> flash_event -> flash_core -> ftl -> flash_test -> main
```

模型关注软件可观察行为：存储体结构、SPI 指令接口、读写擦行为、状态寄存器、内部 busy 时序、保护约束、Deep Power-Down、Reset 和 Security Register。它不模拟电压、电流、封装和真实 SPI 波形。

## 存储结构

BY25Q64AS 是 64Mbit SPI NOR Flash：

```text
8 MiB array: 0x000000 - 0x7FFFFF
├── 128 x 64 KiB blocks
├── 256 x 32 KiB half-blocks
├── 2048 x 4 KiB sectors
└── 32768 x 256 B programmable pages
```

后端阵列镜像文件为 `storage_by25q.bin`。默认配置会在每次运行时重建该文件，大小为 8 MiB。

## 已实现行为

- 24-bit byte address。
- `WEL/WIP` 状态机。
- 三个状态寄存器：SR1、SR2、SR3。
- `QE` 控制 Quad 指令。
- `BP4..BP0 + CMP` 阵列保护范围。
- `SRP1/SRP0 + /WP` 状态寄存器保护。
- `LB1/LB2/LB3` Security Register OTP 锁位。
- NOR 页编程使用 `old & new`，即 bit 只能从 `1` 写成 `0`。
- 4 KiB sector erase、32 KiB block erase、64 KiB block erase、chip erase。
- Program/Erase Suspend 和 Resume。
- Deep Power-Down 和 Release。
- `66h + 99h` 软件复位序列。
- 3 个 256 B Security Register。
- 简化 SFDP、Unique ID 和 ID 读取。
- 事件驱动 busy 模式：program/erase/write-status 进入 pending，`WAIT` 或状态轮询推进时间。

## 主要指令事件

```text
WRITE_ENABLE / WRITE_DISABLE
READ_STATUS_1 / READ_STATUS_2 / READ_STATUS_3
WRITE_STATUS_1 / WRITE_STATUS_2 / WRITE_STATUS_3
READ_DATA / FAST_READ
DUAL_OUTPUT_FAST_READ / DUAL_IO_FAST_READ
QUAD_OUTPUT_FAST_READ / QUAD_IO_FAST_READ / QUAD_IO_WORD_FAST_READ
PAGE_PROGRAM / QUAD_PAGE_PROGRAM / FAST_PAGE_PROGRAM
SECTOR_ERASE / BLOCK_ERASE_32K / BLOCK_ERASE_64K / CHIP_ERASE
PROGRAM_ERASE_SUSPEND / PROGRAM_ERASE_RESUME
DEEP_POWER_DOWN_CMD / RELEASE_POWER_DOWN
READ_MANUFACTURER_DEVICE_ID / READ_JEDEC_ID / READ_UNIQUE_ID
READ_SECURITY_REGISTER / ERASE_SECURITY_REGISTER / PROGRAM_SECURITY_REGISTER
READ_SFDP
ENABLE_RESET / RESET_DEVICE
WAIT
```

## 构建和运行

```bash
cd /home/wsl/project/by25q
make
make run
```

清理：

```bash
make clean
```

## 配置

默认配置文件是 `by25q.conf`。常用项：

```text
MEMORY_SIZE 8388608
PAGE_SIZE 256
SECTOR_SIZE 4096
BLOCK32_SIZE 32768
BLOCK64_SIZE 65536
F_R_MHZ 55
F_C_MHZ 108
T_PP_US 600
T_SE_US 50000
T_BE32_US 150000
T_BE64_US 250000
T_CE_US 25000000
RESET_STORAGE_ON_START 1
```

`USE_MAX_TIME=1` 时使用数据手册中的最大操作时间。

## 测试覆盖

`flash_test.cpp` 当前会验证：

- JEDEC ID：`68 40 17`。
- WREN -> 4 KiB sector erase -> WIP 轮询。
- Page Program 和 Read。
- 不擦除二次编程：`0xAA & 0xF0 = 0xA0`。
- 写 SR2 设置 `QE` 后执行 Quad Page Program 和 Quad Read。
- Security Register 擦除、编程和读取。
- Deep Power-Down 中普通命令被忽略，Release 后恢复。

正常结束会输出：

```text
Test Result: PASS
```
未验证！！！！！