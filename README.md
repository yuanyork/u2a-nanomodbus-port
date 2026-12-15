# RH850/U2A16 双核共享 SPI · 裸机 EEPROM 队列

PE0、PE1 各有一份私有 UserE2 队列。每个主循环调用一次 E2_Service(&UserE2)，每次最多执行一次阻塞式 BSP 调用。片选、WREN、写入和 WIP 等待都由库完成，整个调用期间持锁。两页之间释放锁，另一核有机会访问自己的芯片。互斥锁不保证严格轮流。

## 编译和启动

将各自工程的 e2_project.h 所在目录加入头文件搜索路径。tests/ 中的 BspInterface.h 和 e2_project.h 仅供主机模拟，目标工程须排除整个 tests/ 目录。PE1 等待超时后队列保持未初始化，启动条件满足后可重新调用 UserE2_Init。初始化成功后再次调用会返回 false，防止清空活动队列和误解锁。

1. 两个工程各加入 src/e2_queue.c、src/user_e2.c 和 ports/rh850_ccrh/spi_bus_lock.asm，头文件路径加入 include、src 和原厂 BSP 目录。确认两个工程都能合法调用各自 BSP，尤其核对 PE1 库、外设访问权限和初始化要求。
2. 将 config/e2_project.example.h 复制为各自的 e2_project.h。分别设置 E2_PE、E2_LOCAL_CHIP，核实 chip 编号、容量、页大小、单次长度上限、地址单位及超时。按 BspInterface.h 调整 user_e2.c 的两个原型调用和 E2_MAP_RESULT。示例假设返回 0 代表成功且总线空闲。若返回 void、成功码不同或有异步传输，须适配真实完成条件。只有确认 CS 已释放、硬件已停止时才返回 BSP_OK_IDLE 或 BSP_ERROR_IDLE。
3. 两个映像将 SPI_LOCK.bss 映射至同一块支持跨核原子访问的共享 CRAM，8 字节、4 字节对齐，核对 map 和已有共享段。公共启动代码在两核进入应用前清零一次，PE1 不得再次清零。初始化微秒计时器后，PE0 独占完成 BSP 初始化和必要的启动读取，再调用 UserE2_Init(NowUs, 100000U) 发布就绪。PE1 调用同一接口等待，超时预算应覆盖 PE0 启动读取。初始化失败进入系统故障处理。单核复位须先协调两核停用总线。
4. 主循环周期调用 E2_Service，处理 E2_BUS_UNSAFE 并触发协调恢复。上电后所有共享控制器访问都须经过同一把锁。队列只允许所属核单一前台上下文操作，中断通过事件通知前台。每核默认四个槽，每个槽最多 256 字节，静态分配。测试文件 test_queue.c 只用于 PC。

## 写请求接入示例

```c
static bool pending;
static bool in_flight;
static E2Status result;

static void finished(void *ctx, E2Status status, const uint8_t *data, uint32_t confirmed)
{
    (void)ctx;
    (void)data;
    (void)confirmed;
    in_flight = false;
    result = status;  /* 业务检查失败状态并决定恢复方式 */
}

void SaveStep(const uint8_t *record)
{
    if (pending && !in_flight) {
        result = E2_Write(&UserE2, 62U, record, 204U, finished, NULL);
        if (result == E2_ACCEPTED) {
            pending = false;
            in_flight = true;
        }
    }
}
```

示例适用于只需保存最新值的标志位。业务更新 record 后置 pending，调用者保证接收前数据有效。E2_FULL 表示未接收，保留请求。事件日志需要逐条保存，满队列时上游应保留尚未接收的事件。E2_ACCEPTED 表示写数据已复制，只有回调 E2_DONE 才表示所有分段均由 BSP 报告成功。

读用 E2_Read(&UserE2, address, length, callback, context)。回调内复制读出的数据，返回后槽位可以复用。context 必须持续有效至回调结束。回调期间当前槽仍被占用，禁止递归调用 Service 或重新初始化队列。

## 时限和故障

- 地址 62、长度 204、页长及单次上限 64 时，依次写入 2、64、64、64、10 字节。本核 FIFO 保证同一请求的各段顺序。多次独立提交的读改写需要业务状态机串行化。掉电一致性需要业务记录协议支持。
- E2_RETRY 表示尚未进入 BSP。每段首次争用后开始计时，超时返回 E2_TIMEOUT，等待队首的时间和 BSP 内部执行时间另计。使用示波器或时间戳实测最坏耗时，若单次调用超过主循环预算，需调整执行时机或取得异步 BSP。
- BSP_ERROR_IDLE 会释放锁并回调 E2_FAULT。confirmed 仅统计此前成功的字节数，当前失败段可能已部分写入，先读回核对。无法确认总线空闲时保留锁，终止本核队列并回调 E2_BUS_UNSAFE，另一核争用超时也不能强制解锁。BSP 卡死不返回时依赖系统看门狗和协调复位。

## PC 测试

在项目根目录使用 C11 编译器和 CMake。queue_test 测试分页、重试和错误处理，adapter_test 将两个核的适配层分别编译后连接到模拟 BSP。

    cmake -S . -B build
    cmake --build build
    ctest --test-dir build --output-on-failure
