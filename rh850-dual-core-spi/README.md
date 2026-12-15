# RH850/U2A16 双核共享 SPI

**已有封闭 BSP 的工程请使用 [BSP 队列接入说明](bsp_queue/README.md)**。该版本在每次阻塞式 `BspE2*` 调用外加锁，由各核的本地队列保存请求。下文的帧级方案适用于应用能直接控制片选和 SPI 帧的工程。

核 0 通过 CS0 访问 EEPROM0，核 1 通过 CS1 访问 EEPROM1。两颗 25LC256 共用一个 MSPI 控制器及 SCK、MOSI、MISO，各有独立的低有效 GPIO 片选。示例使用 25LC256 的 16 位地址、32 KiB 容量和 64 字节页。芯片内部写周期最长 5 ms。[Microchip 25LC256 数据手册](https://ww1.microchip.com/downloads/aemDocuments/documents/MPD/ProductDocuments/DataSheets/25AA256-25LC256-SPI-Bus-Serial-EEPROM-20001822J.pdf)

## 锁的范围

```text
核 0   [拿锁 / CS0↓ / WRITE / CS0↑ / 放锁]── EEPROM0 写入 ──[RDSR]
核 1                              [拿锁 / CS1↓ / WRITE / CS1↑ / 放锁]── EEPROM1 写入 ──[RDSR]
```

两个主循环通过上层 `SharedSpi_Transfer()` 访问总线。上层模块持有唯一一把跨核锁，片选、收发和错误清理接口只处理硬件。取锁失败时，上层返回 `SPI_RETRY`，由 EEPROM 状态机在下次轮询时重试。

每次 SPI 帧最多 67 字节。上层拿锁后拉低本核片选，等最后一位发送完毕，拉高片选再解锁。控制器报错或超时后，先停止时钟并清理控制器，再拉高片选并解锁。

`WREN`、`WRITE`、`RDSR` 和 `READ` 分别使用独立的片选帧。每颗 EEPROM 由所属核的主循环管理，另一核可以在这些帧之间访问它自己的 EEPROM。主循环周期调用 `Eeprom_Poll()`，每次最多发一帧。写入状态机自动分页，轮询 WIP，并读取每页校验。WIP 和总线争用均有超时处理。中途报错时，之前完成的页可能已经写入，应用应按读回结果决定如何恢复。

## 代码位置

| 文件 | 职责 |
| --- | --- |
| `src/shared_spi.c` | 跨核锁、片选与传输错误清理 |
| `src/eeprom.c` | 非阻塞写、跨页拆分、WIP 轮询和读回校验 |
| `ports/rh850_ccrh/spi_bus_lock.asm` | RH850 原子取锁、释放和共享锁字 |
| `ports/rh850_baremetal/spi_port.c` | 核 ID、GPIO 片选和有超时的 MSPI 轮询 |
| `ports/rh850_baremetal/board_mspi.h` | 板级 MSPI、GPIO 和计时器接口 |
| `ports/rh850_baremetal/core_main.c` | 核 0 和核 1 的裸机主循环 |
| `ports/host/spi_bus_lock.c` | PC 上用于模拟的 C11 原子锁 |
| `examples/host_demo.cpp` | 双线程 SPI/EEPROM 模拟和验证 |

## 可选的 PC 双线程测试

需要 CMake、C11/C++17 编译器和线程库。在本 README 所在目录执行以下命令。

```sh
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

示例在同一地址往两颗模拟芯片写入不同数据，验证写入窗口重叠且两颗芯片的数据正确。它也检查跨页写、总线争用、错误恢复、计时器回绕和跨核误用。

## 接入 RH850/U2A16 裸机工程

1. 将 `src/` 和 `ports/rh850_baremetal/` 下的 C 文件和 `ports/rh850_ccrh/spi_bus_lock.asm` 加入 CC-RH 工程，选择 G4MH，并配置 `include/` 搜索路径。用工程的 BSP 或 MCAL 实现 `board_mspi.h`。根据原理图指定同一个 MSPI 实例、数据通道和两个 GPIO 片选。初始化 MSPI 主机、8 位、模式 0、MSB 先发，使用软件片选。将 `HOLD`、`WP` 按器件要求接到非触发电平。配置 GPIO 输出前先准备片选高电平。板级读写须正确处理 TX/RX、错误和最后一位完成标志。示例按 4 MHz SCK 设置 500 µs 整帧预算。改时钟时按最坏帧长和中断延迟调整。[Renesas RH850/U2A 文档](https://www.renesas.com/en/products/rh850-u2a?tab=documentation)
2. 将链接段 `SPI_LOCK.bss` 放到支持跨核原子访问的共享 CRAM，以 4 字节对齐。两核须有读写权限，访问同一物理地址并使用一致的非缓存映射。若两核分别链接，两个映像须将锁段定位到同一地址，由公共启动流程统一初始化。锁字用 `LDL.W/STC.W` 从 0 原子改为 1，并用 `SYNCM` 约束取锁和释放时的内存顺序。[RH850 G4MH 软件手册](https://www.renesas.com/en/document/mas/rh850g4mh-users-manual-software)
3. 在两个核进入 C 入口前，由公共启动代码一次性清零整个 8 字节的 `SPI_LOCK.bss`（就绪字和锁字），初始化各核栈和微秒计时器。确保 PE1 的启动代码不会再次清零共享段。`Board_CoreId()` 返回逻辑核号 0 或 1。`Board_RunForeground()` 处理其他前台工作及看门狗，空闲时可直接返回。
4. PE0 调用 `Core0_Main()`，初始化控制器、片选和共享锁，再发布就绪标志。PE1 调用 `Core1_Main()`，等待就绪，超时 100 ms 后进入板级故障处理。两核主循环约每 100 µs 推进一次各自的状态机。SPI 争用时留到下轮重试。中断不得直接操作该控制器。单核异常复位时应协调两核停止访问，再共同启动。
5. 演示每次启动在两颗 EEPROM 的地址 62 至 65 写入不同的四字节数据。上板前将 `DEMO_ADDRESS` 改为应用预留的测试地址。在调试器中检查 `Core0_EepromResult` 和 `Core1_EepromResult`，两者均为 `EEPROM_OK` 表示读回校验成功。

目标工程使用 C99 和 CC-RH 汇编。CMake、C++ 线程及 `ports/host/` 仅用于 PC 测试。板级寄存器、引脚、计时器及复位处理由项目 BSP 提供。
