# RH850/U2A16 双核共享 SPI

核 0 通过 CS0 访问 EEPROM0，核 1 通过 CS1 访问 EEPROM1。两颗 25LC256 共用一个 MSPI 控制器及 SCK、MOSI、MISO，各有独立的低有效 GPIO 片选。示例使用 25LC256 的 16 位地址、32 KiB 容量和 64 字节页。芯片内部写周期最长 5 ms。[Microchip 25LC256 数据手册](https://ww1.microchip.com/downloads/aemDocuments/documents/MPD/ProductDocuments/DataSheets/25AA256-25LC256-SPI-Bus-Serial-EEPROM-20001822J.pdf)

## 锁的范围

```text
核 0   [拿锁 / CS0↓ / WRITE / CS0↑ / 放锁]── EEPROM0 写入 ──[RDSR]
核 1                              [拿锁 / CS1↓ / WRITE / CS1↑ / 放锁]── EEPROM1 写入 ──[RDSR]
```

所有任务通过上层 `SharedSpi_Transfer()` 访问总线。上层模块持有唯一一把跨核锁，片选、收发和错误清理接口只处理硬件。取锁失败时，上层返回 `SPI_RETRY`，由 EEPROM 状态机在下次调度时重试。

每次 SPI 帧最多 67 字节。上层拿锁后拉低本核片选，等最后一位发送完毕，拉高片选再解锁。控制器报错或超时后，先停止时钟并清理控制器，再拉高片选并解锁。

`WREN`、`WRITE`、`RDSR` 和 `READ` 分别使用独立的片选帧。每颗 EEPROM 由所属核上的一个任务管理，另一核可以在这些帧之间访问它自己的 EEPROM。任务周期调用 `Eeprom_Poll()`，每次最多发一帧。写入状态机自动分页，轮询 WIP，并读取每页校验。WIP 和总线争用均有超时处理。中途报错时，之前完成的页可能已经写入，应用应按读回结果决定如何恢复。

## 代码位置

| 文件 | 职责 |
| --- | --- |
| `src/shared_spi.c` | 跨核锁、片选与传输错误清理 |
| `src/eeprom.c` | 非阻塞写、跨页拆分、WIP 轮询和读回校验 |
| `ports/rh850_ccrh/spi_bus_lock.asm` | RH850 原子取锁、释放和共享锁字 |
| `ports/rh850_autosar/spi_port_autosar.c` | 核 ID、GPIO 片选和有超时的 MSPI 轮询 |
| `ports/rh850_autosar/board_mspi.h` | 板级 MSPI、GPIO 和计时器接口 |
| `ports/rh850_autosar/core_tasks.c` | 核 0 和核 1 的独立任务入口 |
| `ports/host/spi_bus_lock.c` | PC 上用于模拟的 C11 原子锁 |
| `examples/host_demo.cpp` | 双线程 SPI/EEPROM 模拟和验证 |

## PC 上运行

需要 CMake、C11/C++17 编译器和线程库。在本 README 所在目录执行以下命令。

```sh
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

示例在同一地址往两颗模拟芯片写入不同数据，验证写入窗口重叠且两颗芯片的数据正确。它也检查跨页写、总线争用、错误恢复、计时器回绕和跨核误用。

## 接入 RH850/U2A16

1. 将 `src/` 和 `ports/rh850_autosar/` 下的 C 文件和 `ports/rh850_ccrh/spi_bus_lock.asm` 加入 CC-RH 工程，选择 G4MH，并配置 `include/` 搜索路径。用工程的 BSP 或 MCAL 实现 `board_mspi.h`。根据原理图指定同一个 MSPI 实例、数据通道和两个 GPIO 片选。初始化 MSPI 主机、8 位、模式 0、MSB 先发，使用软件片选。将 `HOLD`、`WP` 按器件要求接到非触发电平。配置 GPIO 输出前先准备片选高电平。板级读写须正确处理 TX/RX、错误和最后一位完成标志。示例按 4 MHz SCK 设置 500 µs 整帧预算。改时钟时按最坏帧长和调度延迟调整。[Renesas RH850/U2A 文档](https://www.renesas.com/en/products/rh850-u2a?tab=documentation)
2. 将链接段 `SPI_LOCK.bss` 放到支持跨核原子访问的共享 CRAM，以 4 字节对齐。两核须有读写权限，访问同一物理地址并使用一致的非缓存映射。若两核分别链接，两个映像须将锁段定位到同一地址，由公共启动流程统一初始化。锁字用 `LDL.W/STC.W` 从 0 原子改为 1，并用 `SYNCM` 约束取锁和释放时的内存顺序。[RH850 G4MH 软件手册](https://www.renesas.com/en/document/mas/rh850g4mh-users-manual-software)
3. 共享 RAM 就绪后，由公共启动流程调用一次 `Rh850Spi_InitBeforeTasks()`。它初始化片选和控制器，并调用 `SharedSpi_Init()` 清零锁字。成功后再启用两核任务。AUTOSAR 示例使用 OS 获取核 ID 和调度任务。将 `EepromCore0Task`、`EepromCore1Task` 绑到对应的核并以 100 µs 周期激活，按实际生成的 OS 核 ID 调整 `SpiPort_CoreId()`。演示任务每次启动向偏移 62 写入 4 个字节，可在调试器查看两核结果。启用前把 `DEMO_ADDRESS` 改到应用保留的测试区域。
4. 每颗芯片保持一个 EEPROM 任务。若同核有多个调用者，由该任务管理请求，或为整笔 EEPROM 操作加本核设备锁。SPI 锁在任务上下文申请，争用时任务立即返回。若移植为 DMA，返回成功前须等 DMA 和 MSPI 最后一位均完成，错误路径也须先终止 DMA 再释放片选和锁。核异常复位后，由系统故障处理协调两核停止访问，再初始化 MSPI 和共享锁。

目标端需要工程内的 MSPI 实例、引脚映射、BSP 和 OS 配置。仓库里的 PC 示例可以独立构建和运行。
