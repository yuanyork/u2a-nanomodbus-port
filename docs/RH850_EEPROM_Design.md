# RH850 U2A16 双 EEPROM 跨核存储服务详细设计

**评审稿 v1.0　｜　2026-12-25　｜　FreeRTOS · PE0 / PE1 / PE2 · CAV25128 × 2**

> PE0 只访问 EEPROM0，PE1 只访问 EEPROM1。PE2 的一个 StorageTask 持有 SPI 和两个片选。每轮各推进一个设备步骤。芯片内部编程期间释放总线，另一颗可以继续工作。

**评审顺序**　§1–2 确认资源边界与接口，§3–4 检查跨核交接和调度，§5–6 审查 C 代码与 SPI 适配，§7–8 确定写入承诺和恢复策略，§9–10 核算时序、寿命与验收条件。

## 1　范围与架构决策

| 类别 | 约定 | 影响 |
|---|---|---|
| 已确定 | 两颗芯片固定分给 PE0、PE1，共用 PE2 的 SPI | 禁止客户端传设备号、片选或裸指针 |
| 建议基线 | 每个客户端核同时最多一个未消费请求，最多 1024 B | 两块 1 KiB 共享区，无动态分配，无第二级服务队列 |
| 建议基线 | 物理读写异步，SPI 单次传输同步且有硬件超时 | PE2 每轮不等待内部编程，不等待客户端确认 |
| 待确认 | 只有 StorageTask 操作这一路 SPI，含诊断、ISR、DMA、启动程序 | 有其他访问者时须统一仲裁，不能直接沿用免锁结论 |
| 待确认 | 1 ms 服务周期、10 MHz SPI、10 ms 单页忙超时 | 都是评估值。实际值由板级时序、调度预算和数据手册决定 |

~~~mermaid
flowchart TD
  A["PE0 本核调用者"] --> B["通道 0 · 共享槽 0"]
  C["PE1 本核调用者"] --> D["通道 1 · 共享槽 1"]
  B <--> E["PE2 · StorageTask"]
  D <--> E
  E --> F["Job 0"]
  E --> G["Job 1"]
  F --> H["共用 Eep_Step 及 SPI 适配层"]
  G --> H
  H --> I["CS0 · EEPROM0"]
  H --> J["CS1 · EEPROM1"]
~~~

### 1.1 代码组织

| 文件 | 所在核 | 公开入口及约束 |
|---|---|---|
| storage.h / storage_client.c | PE0、PE1 | Submit、Poll、Take。封装本核并发和数据复制 |
| storage_port.h / storage_port.c | 三核 | 绑定现有 IPC 和共享 CRAM，提供发布、获取、会话握手 |
| storage_service.c | PE2 | 固定通道映射、参数复查、分派、终态发布、故障隔离 |
| eep.c / eep.h | PE2 | §5 的单步执行器，处理分页、忙检测和分段读回 |
| eep_spi.c | PE2 | 唯一依赖板级 SPI/CS/计时 API 的模块 |
| storage_record.c | PE2，可选 | 仅关键块需要，负责版本、CRC、提交与恢复 |

每颗器件只保存一份活动 Job。服务层根据槽位和 Job 的终态调度，不再复制一套 WRITE、WAIT、VERIFY 状态。若系统已有可靠 IPC 描述符队列，可把槽号当作消息，仍保留数据槽的所有权规则。

### 1.2 并发边界

- 同核多任务以本核短锁争用提交权。仅保护占用标志、令牌和消费权，锁外复制 1 KiB。禁止 ISR 调用客户端 API。
- 不允许跨核持锁等待响应。PE2 的 Job、SPI 配置、读回暂存只由 StorageTask 访问。高优先级控制任务允许抢占，不能改动该 SPI 寄存器或片选。
- 两个逻辑通道独立，仍共用 SPI 控制器、MISO 和 PE2 调度时间。硬件总线故障可能影响两端。
- 客户端核内业务数据的一致性由数据所有者保证。提交复制期间禁止并发改写源对象，可先在业务锁下取本地快照。

## 2　客户端 API 与可观察行为

~~~c
typedef struct {
    uint32_t epoch;    /* 本通道握手代次 */
    uint32_t seq;      /* 代次内单调递增 */
} StorageToken;

typedef enum {
    ST_ACCEPTED, ST_BUSY, ST_INVALID, ST_OFFLINE, ST_STALE,
    ST_PENDING, ST_OK, ST_IO, ST_VERIFY, ST_UNKNOWN, ST_SMALL
} StorageStatus;

StorageStatus Storage_SubmitWrite(uint32_t addr, const void *src,
                                  uint32_t len, StorageToken *out);
StorageStatus Storage_SubmitRead(uint32_t addr, uint32_t len,
                                 StorageToken *out);
StorageStatus Storage_Poll(StorageToken id);
StorageStatus Storage_Take(StorageToken id, void *dst, uint32_t capacity);
~~~

| 调用 | 合同 |
|---|---|
| SubmitWrite | 拒绝空指针、零长度、越界、不可用会话。成功返回前已复制全部写数据，源缓冲区可以复用 |
| SubmitRead | 不保存用户目标指针。成功后由 Take 将完整结果复制给调用者 |
| Poll | 只查询，不释放槽。当前令牌返回 PENDING 或最终状态，旧令牌返回 STALE |
| Take | 仅终态可消费。读成功要求 dst 足够大，否则 SMALL 且保留结果。写或错误结果可传 NULL、0。消费一次后令牌失效 |
| 第二次提交 | 同核前一请求尚未消费时立即 BUSY，另一核不受影响。业务方合并周期快照或稍后再试 |

只有 ACCEPTED 才填充令牌。成功提交后必须安排消费，包括失败结果。客户端只允许一个消费方，Poll 和 Take 在本核同步后检查同一令牌。seq 回绕前重新握手。客户端等待超时只代表尚未获知结果，禁止直接释放槽或自动重发。

**读语义**　读取指定物理区间，返回完整快照。失败时不向用户复制部分数据。同一核写后读需先消费写结果。高频读取建议使用客户端本地业务镜像，另设 persisted_version，收到对应版本的成功结果才更新它。

**权限边界**　示例采用片内偏移。若引入 §8 的持久化记录，业务入口改为 block_id，PE2 按通道查表映射，拒绝对保留页的原始写入。芯片边界检查不能替代分区检查。

## 3　跨核协议与 CRAM 布局

每个通道固定一个共享槽。推荐使用两个单写者序号，避免多核对同一个状态字执行读改写。

~~~c
typedef struct {
    uint32_t epoch, op, addr, len;
    uint8_t  data[1024];
    uint32_t result, detail;
    /* req_seq 和 done_seq 由平台层提供对齐的原子访问 */
    uint32_t req_seq, done_seq;
} SharedSlot;
~~~

这是字段示意。量产布局显式约定字段偏移、对齐、编译器 ABI、字节序和共享段地址，三核静态断言。状态字段只允许通过平台同步原语访问。若需手动维护缓存，分离不同写者的控制字到独立缓存行，避免清理一行覆盖对方更新。优先使用平台验证过的共享内存区和 IPC 原语。

| 时点 | 客户端 PE0 / PE1 | 服务端 PE2 |
|---|---|---|
| 握手完成 | req_seq 与 done_seq 同为初值，local_busy 为假 | Job 空闲，通道映射已固定 |
| 占用 | 本核锁内设置 local_busy，分配令牌 | 不访问尚未发布的数据 |
| 提交 | 填字段和数据，以 release 发布 req_seq，必要时通知 PE2 | acquire 读 req_seq，确认有新请求并检查 epoch |
| 执行 | 不得修改描述符或数据区 | 拷贝描述符至私有 Job，写请求只读 data，读请求填写 data |
| 结束 | acquire 读 done_seq，匹配当前令牌后读取结果 | 先写 result、detail 和读数据，再 release 发布 done_seq |
| 消费 | Take 完成复制后才清 local_busy | req_seq 等于 done_seq 时不重复执行 |

**关键约束**　序号相等仅能说明 PE2 没有待处理请求。客户端能否覆盖旧结果还取决于本地消费状态。通知只用于唤醒，丢失后可通过轮询恢复。不要同时维护两个独立的真值来源。

RH850 移植时核对 CRAM 区域属性、硬件一致性、编译器重排和对齐访问原子性。单独使用 volatile 不构成发布协议。若采用 SYNCM，需依据所用内核和 GHS 工具链验证屏障、编译器约束及必要的缓存维护。启动代码不得在其他核运行期间清零共享区。

## 4　PE2 调度与设备隔离

~~~text
StorageTask 每次被唤醒
    对通道 0、1 各执行一次 Service_Step
        若总线故障，停止新传输并进入统一恢复
        若设备隔离，最多执行一次恢复探测，随后返回
        若本设备空闲，尝试获取已发布请求
            无请求则立即返回
            校验会话、操作码、地址、长度和区域权限
            建立本核私有 Job，device 取通道映射
        执行一次 Eep_Step
        若终态，记录诊断，向共享槽发布一次结果
            有未决写入或硬件故障时先隔离设备
            解除 Job 对共享 data 的引用后才允许客户端复用
    记录本轮耗时、超期次数，等待下一周期
~~~

固定顺序即可保证每轮各获得一次机会，前提是所有分支有界。禁止在内部 while 等就绪、重试到成功、等待响应队列腾空或一次性读完整个 1 KiB。必要时轮换首个通道。启动及故障恢复必须确认设备就绪后再接单。

FreeRTOS 使用周期唤醒时检查 pdMS_TO_TICKS(1) 大于 0。若系统节拍不支持，则采用定时器通知或调整服务周期。任务优先级低于关键控制任务。超期时记录遗漏周期并重新对齐，避免连续补跑挤占 CPU。SPI 等待超时应使用传输期间仍能推进的计时源。

## 5　设备执行器参考实现

以下 C11 代码只实现单个设备的原始区间读写。两个实例共用同一函数。每个写分片完成后立即回读比对，匹配后才推进偏移。读取也限制到 64 B，以控制单次占用总线的时间。读分片大小可独立调整。

~~~c
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

enum { CAP = 16384, PAGE = 64, MAX_LEN = 1024, BUSY_MS = 10 };
typedef enum { READ_OP, WRITE_OP } Op;
typedef enum { READ_CHUNK, PROGRAM, WAIT_READY, VERIFY, END } Phase;
typedef enum { RUN, OK, BAD, IO, MISMATCH, UNKNOWN } Result;
typedef enum { READY, BUSY, STATUS_IO } ReadyState;
typedef struct {
    unsigned dev;
    uint32_t base, len, pos, n, started;
    uint8_t *buf;
    uint8_t check[PAGE];
    Phase phase;
    Result result;
} Job;

extern uint32_t now_ms(void);
extern bool program_page(unsigned, uint32_t, const uint8_t *, uint32_t);
extern ReadyState status_of(unsigned);
extern bool read_bytes(unsigned, uint32_t, uint8_t *, uint32_t);

static Result finish(Job *j, Result r)
{
    j->phase = END;
    j->buf = NULL;
    return j->result = r;
}

/* j 是服务私有的空闲实例。wire_op 在转换为枚举前校验。 */
Result Eep_Start(Job *j, unsigned dev, uint32_t wire_op,
                 uint32_t a, uint8_t *p, uint32_t len)
{
    if (dev >= 2 || !p || !len || len > MAX_LEN ||
        a >= CAP || len > CAP - a ||
        (wire_op != WRITE_OP && wire_op != READ_OP))
        return finish(j, BAD);
    *j = (Job){ .dev = dev, .base = a, .len = len, .buf = p,
                .phase = wire_op == WRITE_OP ? PROGRAM : READ_CHUNK,
                .result = RUN };
    return RUN;
}

Result Eep_Step(Job *j)
{
    if (j->phase == END) return j->result;
    uint32_t a = j->base + j->pos;
    uint32_t left = j->len - j->pos;
    uint8_t *p = j->buf + j->pos;
    switch (j->phase) {
    case PROGRAM: {
        uint32_t room = PAGE - a % PAGE;
        j->n = left < room ? left : room;
        if (!program_page(j->dev, a, p, j->n))
            return finish(j, UNKNOWN);
        j->started = now_ms();
        j->phase = WAIT_READY;
        return RUN;
    }
    case WAIT_READY:
        switch (status_of(j->dev)) {
        case READY:
            j->phase = VERIFY;
            return RUN;
        case BUSY:
            if ((uint32_t)(now_ms() - j->started) < BUSY_MS)
                return RUN;
            return finish(j, UNKNOWN);
        default:
            return finish(j, UNKNOWN);
        }
    case VERIFY:
        if (!read_bytes(j->dev, a, j->check, j->n))
            return finish(j, UNKNOWN);
        if (memcmp(p, j->check, j->n) != 0)
            return finish(j, MISMATCH);
        j->pos += j->n;
        j->phase = PROGRAM;
        break;
    case READ_CHUNK:
        j->n = left < PAGE ? left : PAGE;
        if (!read_bytes(j->dev, a, p, j->n))
            return finish(j, IO);
        j->pos += j->n;
        break;
    default:
        return finish(j, UNKNOWN);
    }
    return j->pos == j->len ? finish(j, OK) : RUN;
}
~~~

**调用前提**　Job 必须非空，只有 Start 返回 RUN 才允许推进。启动时服务独立标记 active=false，不能把零初始化的 phase 当作空闲。buf 指向已取得所有权的固定槽，至少 len 字节。底层 SPI 返回前必须停止对缓冲区的一切访问，含错误退出时的 DMA。若无法停止，应冻结该槽并走硬件恢复，不得发布可回收结果。

## 6　SPI 端口合同与写入成功判据

| 函数 | 实现要求 | 失败处理 |
|---|---|---|
| program_page | 检查页边界，按 dev 选唯一 CS。WREN (06h) 后拉高 CS。独立 RDSR (05h) 检查 WEL 和就绪。WRITE (02h) 加高、低地址字节及数据，最后拉高 CS | 记录故障子阶段。任何可能已发出的写按 UNKNOWN 处理 |
| status_of | 单次 RDSR，先判总线错误，再解析 RDY 位。忙返回 BUSY，空闲返回 READY | 读状态失败不可当 READY，连续异常值需诊断 |
| read_bytes | READ (03h) 加两字节地址，收满指定字节后撤销 CS | 不比较未填满的缓冲区 |
| now_ms | 单调无符号毫秒计数，允许回绕。单次观测间隔远小于计数全周期 | 不用循环次数代替经过时间 |

每次事务先确保另一个片选无效，正常和异常路径都应撤销 CS。SPI 控制器自身的等待也要有界，不能指望外层 10 ms 定时器打断卡死的同步函数。校验 SPI 模式、电压下允许的最高频率、CS 高电平间隔以及 WP、HOLD 管脚。抓波形确认 WREN 与 WRITE 分成独立片选周期。

| 执行器结果 | 客户端结果 | 业务动作 |
|---|---|---|
| RUN | ST_PENDING | 等待，无需重复提交 |
| OK | ST_OK | 读已全部完成，或写入的每个分片均已回读一致 |
| BAD | ST_INVALID | 修正参数，禁止启动 SPI |
| IO | ST_IO | 读失败，不消费部分数据 |
| MISMATCH | ST_VERIFY | 数据不同，记录首个失败分片偏移。此前通过的分片可能已更新 |
| UNKNOWN | ST_UNKNOWN | 内容未能确认，先恢复并读取实际内容，再决定是否重写 |

写入全程不强制观察到 BUSY，短编程可能在两次调度之间完成。相同内容回读一致只能证明目标数据符合预期，无法证明芯片确实执行了新编程。回读无法覆盖读写均选错芯片或地址的共因故障，生产测试应使用两颗不同的哨兵数据和片选波形。

## 7　超时、复位与故障隔离

**默认不自动重写。** 首版使用显式终态，防止请求失控。需要重试时仅允许服务层决策，不能让业务、服务、驱动同时重试。可先对不一致页重新读取一次，确认芯片就绪、未保护且目标为幂等快照后才考虑有限重写。保留原始快照直至重试结束。无法确认完成的操作不得重复执行累计加一类动作。

| 事件 | 处理顺序 |
|---|---|
| 单芯片长忙 | 发布 UNKNOWN 并隔离该设备，拒绝其新请求。按退避间隔单次探测 RDSR，确认就绪后再核对数据。另一路继续 |
| SPI 控制器异常 | 停止两个实例发令，撤销片选，确认传输已停止。活动写按未知处理，重置控制器后分别探测两颗器件 |
| 客户端复位 | 新客户端不得清槽。PE2 完成或安全终止旧会话并解除引用，确认后更换 epoch，再允许新提交 |
| PE2 复位 | 客户端冻结旧槽。启动后 PE2 先恢复 CS、确认两颗器件状态，与存活端完成停用旧代次握手。未确认写入返回未知并核对物理记录 |
| 全系统冷启动 | 唯一初始化者在其他端停用时建共享区，发布版本及就绪标记。器件就绪、关键记录恢复后各通道分别上线 |
| 计划下电 | 拒绝新写，按电源保持时间安排等待。不能保证有足够时间时，以最后已提交记录为恢复依据 |

会话恢复的最低握手为 OFFLINE → 双方停止旧访问并确认 → 初始化新代次 → READY。重置端必须获得对端的静止确认或系统提供的可靠复位隔离证据。若无法保证，保持离线并由系统协调复位。代次应来自可靠的启动计数或协调器，不能每次局部复位都重新取 1。

诊断至少保留每颗设备的成功数、失败数、最后失败阶段、通道/代次/序号、地址、已验证长度、最后状态寄存器、最大服务耗时和 SPI 超时数。错误日志优先放 RAM，避免 EEPROM 自身异常时递归写日志。

## 8　关键块的掉电恢复与寿命

**§5 只提供写后验证。** 1 KiB 原地写在第 8 页掉电时可能留下新旧混合内容。关键块需要在各自芯片内部保留多个独立槽位。另一核的芯片不充当备份。

以一个 1024 B 关键块为例，每个记录槽占 17 页，即 1088 B。下表是候选格式，落地前核对已有地址分区。

| 槽内偏移 | 大小 | 内容 |
|---|---:|---|
| 0–3 | 4 B | 魔数 |
| 4–7 | 4 B | 格式版本与块 ID，各 16 位 |
| 8–11 | 4 B | 有效长度 |
| 12–15 | 4 B | 持久化版本号，与 IPC 序号独立 |
| 16–19 | 4 B | CRC-32/ISO-HDLC，覆盖字节 0–15 和有效负载 |
| 20–59 | 40 B | 保留，写为 0 |
| 60–63 | 4 B | 独立对齐的提交字，例 0xA55A3CC3，失效值 0 |
| 64–1087 | 1024 B | 负载，按 64 B 分页 |

多字节字段约定小端序，逐字段编码，不直接存储编译器结构体。CRC 自检使用 ASCII 字符串 123456789，期望 0xCBF43926。

1. 在当前有效记录之外选目标槽。先失效目标提交字并回读确认，失败则不动负载。
2. 以 §5 写入并验证负载，再写头部 0–59。每阶段只在子任务成功后推进，写头不能覆盖提交字。
3. 从芯片重新读取头部与负载并复核 CRC、ID、长度和版本。最后写提交字并读回。完成后才向业务报告成功。
4. 重启扫描各槽。先检查提交字、格式、块号和长度上限，再计算 CRC。选择最新有效版本，保留前一有效槽。版本差在半个计数范围内时，以无符号差大于 0 且小于 0x80000000 判断更新。
5. 全部无效时报告恢复失败，只有业务明确定义安全默认值时才加载。提交后响应丢失时，按持久化版本及内容核对。

此流程是可选的上层事务，需要服务持有独立头部缓冲并按阶段调用执行器。其成立依赖掉电时未被操作的旧页保持完整，需通过断电试验验证。

### 8.1 高频写入的容量限制

若每颗芯片每 30 秒写一次完整 1 KiB，连续 10 年按 365 天/年计，单颗约 10,512,000 次提交。数据手册的 100 万次指标有电压、温度和页写条件，单字节更新也会重写对应 4 B ECC 单元。

| 方案 | 单颗最多槽数 | 理想均衡下每个负载位置写次数 | 每个提交字位置约写次数 |
|---|---:|---:|---:|
| 两槽轮换 | 2 | 5,256,000 | 10,512,000 |
| 16 KiB 全部用于 17 页记录 | 15 | 700,800 | 1,401,600 |

提交字每次复用先失效再提交，按两次估算。即便全部容量都给这一个块，提交字仍超过上述标称条件下的次数。**不能据此签署 10 年寿命达标。** 优先把频繁变化字段独立成小记录，减少有效提交频率，或评估更大容量和更高耐久介质。先确认每 30 秒变化的实际字节数，再冻结存储布局。禁止用固定页高频记录当前槽号。

## 9　执行预算与系统验收

分页公式为 ceil(((addr mod 64) + len) / 64)。从地址 0 写 1024 B 需要 16 页，从 0x20 开始需要 32 + 15 × 64 + 32，共 17 页。两颗同时写时各自记录 started，不能共享一个忙计时器。

| 项目 | 估算或约束 |
|---|---|
| 10 MHz 下单页发令 | WREN 1 B、状态检查 2 B、WRITE 67 B，合计 56 µs 线时 |
| 两颗同轮发令 | 约 112 µs，另加软件、片选、抢占和控制器等待 |
| 单页回读 | 地址指令与数据共 67 B，约 53.6 µs |
| 16 页原始写 | 内部编程上限之和 80 ms，不包含状态轮询、回读和调度 |
| 参考实现节拍 | 示例第 0 轮发令，第 6 轮看到就绪，第 7 轮验证，第 8 轮发下一页。16 页约 128 ms，非最坏时限 |

工程上可按每页“发令、最多 K 次状态检查、回读”估算轮数。K 必须结合实际唤醒间隔和驱动耗时推导。单页忙超时只在观察到 BUSY 时触发，任务长时间未获调度时不能作为端到端看门狗。额外计入客户端等待、恢复和提交元数据时间。业务截止时间与设备保护超时分别配置。

**上板必测**　用 GPIO 或硬件时间戳记录 PE2 每轮运行时间、最长关中断时间、SPI 同步等待上限、1 ms 控制任务的启动抖动和完成时间。双核并发写、总线超时和高优先级抢占三类压力下均应满足项目给出的截止期。无调度预算前不能承诺零抖动。

## 10　验证矩阵与评审出口

| 编号 | 注入条件 | 通过判据 |
|---|---|---|
| T01 | PE0 与 PE1 向相同偏移写不同模式 | 两颗内容分别正确，逻辑分析仪看不到双 CS 同时有效 |
| T02 | 页内偏移 0–63，长度 1–1024 | 每次写不跨页，分片总长度正确，回读匹配 |
| T03 | 末地址 0x3FFF 写 1 B 或 2 B、长度 0、超大地址 | 仅合法请求发起 SPI，无加法溢出 |
| T04 | 同核两任务同时提交，提交后修改源变量 | 仅一份 ACCEPTED，另一份 BUSY，芯片保存提交时快照 |
| T05 | 第 8 页写保护或读回篡改 | 不返回 OK，错误偏移正确，未继续写下一页 |
| T06 | 设备 0 永久 BUSY，设备 1 写 1 KiB | 设备 0 隔离，设备 1 独立完成 |
| T07 | 响应通知丢失、重复 Poll、重复 Take | 可查询终态，仅消费一次，不重复编程 |
| T08 | 在 PROGRAM、WAIT、VERIFY 分别复位 PE2 或调用核 | 旧响应不匹配新令牌，握手前不复用槽 |
| T09 | SPI 传输卡死或片选异常 | 有界退出，控制器恢复前不接新传输，两个通道均有明确结果 |
| T10 | 关键块每个阶段随机断电，含提交字写入期间 | 重启只接受完整旧版或新版，绝不接受混合数据 |
| T11 | 双通道满载，叠加控制任务抢占 | 采集实际最大响应时间并满足项目定义的 1 ms 任务时限 |
| T12 | 计数器回绕、非法操作码、读目标过小 | 超时正常，非法请求被拒，读结果保留供再次 Take |

**已做的主机检查**　从本文 §5 提取执行器，用 GCC C11、警告视为错误、未定义行为及边界检查编译。模拟芯片覆盖 65,536 种页内偏移和长度组合、地址边界、毫秒计数回绕、单颗持续忙且另一路完成、回读不一致。检查通过。模型在写命令时立即更新数组，随后模拟忙状态，不能验证掉电、电气时序、真实 IPC 或 FreeRTOS 调度。上述矩阵仍需在集成环境执行。

**合入前确认**　每核是否允许只有一笔未消费请求、是否有其他 SPI 访问入口、是否需要独立核复位、关键块及其写频率、控制任务允许的抖动、实际 SPI 时钟与共享段内存属性。若必须同核排队，优先复用已有 IPC 描述符队列并为每笔在途数据分配独立固定槽，保留 PE2 单任务及设备执行器。

## 参考依据

- [onsemi CAV25128 数据手册](https://www.onsemi.com/pdf/datasheet/cav25128-d.pdf) · 表 2 可靠性与 ECC、写周期、状态寄存器、页写和片选时序。
- [AUTOSAR Classic R24-11 · EEPROM Driver](https://www.autosar.org/fileadmin/standards/R24-11/CP/AUTOSAR_CP_SWS_EEPROMDriver.pdf) · 异步硬件作业及 MainFunction。
- [AUTOSAR Classic R24-11 · NVRAM Manager](https://www.autosar.org/fileadmin/standards/R24-11/CP/AUTOSAR_CP_SWS_NVRAMManager.pdf) · 请求结果、写校验及冗余块语义。

本设计借鉴异步作业与结果查询机制。固定通道、共享槽、逐页校验和提交格式是本项目的工程选择，未声明 AUTOSAR 一致性。
