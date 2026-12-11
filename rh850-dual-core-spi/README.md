# RH850/U2A16 双核共享 SPI

核 0 通过 CS0 访问 EEPROM0，核 1 通过 CS1 访问 EEPROM1。两颗 25LC256 共用一个 MSPI 控制器及 SCK、MOSI、MISO，各有独立的低有效 GPIO 片选。示例使用 25LC256 的 16 位地址、32 KiB 容量和 64 字节页。芯片内部写周期最长 5 ms。[Microchip 25LC256 数据手册](https://ww1.microchip.com/downloads/aemDocuments/documents/MPD/ProductDocuments/DataSheets/25AA256-25LC256-SPI-Bus-Serial-EEPROM-20001822J.pdf)

## 锁的范围

```text
核 0   [拿锁 / CS0↓ / WRITE / CS0↑ / 放锁]── EEPROM0 写入 ──[RDSR]
核 1                              [拿锁 / CS1↓ / WRITE / CS1↑ / 放锁]── EEPROM1 写入 ──[RDSR]
```

每次 SPI 帧最多 67 字节。驱动拿锁后拉低本核片选，等最后一位发送完毕，拉高片选再解锁。控制器报错或超时后，先停止时钟并清理控制器，再拉高片选并解锁。

`WREN`、`WRITE`、`RDSR` 和 `READ` 分别使用独立的片选帧。每颗 EEPROM 由所属核上的一个任务管理，另一核可以在这些帧之间访问它自己的 EEPROM。任务周期调用 `Eeprom_Poll()`，每次最多发一帧。写入状态机自动分页，轮询 WIP，并读取每页校验。WIP 和总线争用均有超时处理。中途报错时，之前完成的页可能已经写入，应用应按读回结果决定如何恢复。

## 代码位置

| 文件 | 职责 |
| --- | --- |
| `src/shared_spi.c` | 跨核锁、片选与传输错误清理 |
| `src/eeprom.c` | 非阻塞写、跨页拆分、WIP 轮询和读回校验 |
| `ports/rh850_autosar/spi_port_autosar.c` | AUTOSAR OS 自旋锁和有超时的 MSPI 轮询 |
| `ports/rh850_autosar/board_mspi.h` | 板级 MSPI、GPIO 和计时器接口 |
| `ports/rh850_autosar/core_tasks.c` | 核 0 和核 1 的独立任务入口 |
| `examples/host_demo.cpp` | 双线程 SPI/EEPROM 模拟和验证 |

## PC 上运行

需要 CMake、C11/C++17 编译器和线程库。在仓库根目录执行以下命令。

```sh
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

示例在同一地址往两颗模拟芯片写入不同数据，验证写入窗口重叠且两颗芯片的数据正确。它也检查跨页写、总线争用、错误恢复、计时器回绕和跨核误用。

## 接入 RH850/U2A16

1. 将 `src/` 和 `ports/rh850_autosar/` 下的 C 文件加入目标工程，并配置 `include/` 搜索路径。用工程的 BSP 或 MCAL 实现 `board_mspi.h`。根据原理图指定同一个 MSPI 实例、数据通道和两个 GPIO 片选。初始化 MSPI 主机、8 位、模式 0、MSB 先发，使用软件片选。将 `HOLD`、`WP` 按器件要求接到有效的非触发电平。配置 GPIO 输出前先准备片选高电平。板级读写须正确处理该通道的 TX/RX 标志、错误标志及最后一位完成标志。示例按 4 MHz SCK 设置 500 µs 的整帧预算，改时钟时按最坏帧长和中断延迟调整。核对板上芯片版本适用的 MSPI 技术更新。[Renesas RH850/U2A 文档](https://www.renesas.com/en/products/rh850-u2a?tab=documentation)
2. 在 AUTOSAR OS 中生成一个 `SpiBusSpinlock`，允许两个任务所属的 OS Application 使用。轮询后端可配置 `LOCK_WITH_RES_SCHEDULER`。确认两个应用都能访问同一 MSPI、片选和计时器，并按 OS 供应商要求配置自旋锁的共享内存及内存顺序。将 `EepromCore0Task`、`EepromCore1Task` 分别绑定到对应的核，用 100 µs 周期激活，按实际生成的 OS 核 ID 调整 `SpiPort_CoreId()`。[AUTOSAR OS 自旋锁规范](https://www.autosar.org/fileadmin/standards/R22-11/CP/AUTOSAR_SWS_OS.pdf#page=107)
3. 由公共启动流程调用一次 `Rh850Spi_InitBeforeTasks()`。确认初始化成功和 OS 自旋锁就绪后，再启用两核的周期任务。`BoardMspi_NowUs()` 返回可回绕的微秒时间，等待时间通过无符号差值计算。演示任务每次启动向偏移 62 写入 4 个字节，可在调试器读取各核的 `Core0_EepromResult` 和 `Core1_EepromResult`。启用前把 `DEMO_ADDRESS` 改到应用保留的测试区域。
4. 每颗芯片保持一个 EEPROM 任务。若同核有多个调用者，由该任务管理请求，或为整笔 EEPROM 操作加本核设备锁。SPI 锁只在任务上下文申请。当前板级后端使用轮询。若移植为 DMA，返回成功前须等 DMA 和 MSPI 最后一位均完成，错误路径也须先终止 DMA 再释放片选和锁。核异常复位后，由系统故障处理协调两核停止访问并重新初始化 MSPI 和 OS 锁。

目标端需要工程内的 MSPI 实例、引脚映射、BSP 和 OS 配置。仓库里的 PC 示例可以独立构建和运行。
