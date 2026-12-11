#include "eeprom.h"
#include "spi_port.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <thread>

namespace {
constexpr uint32_t program_us = 5000;
constexpr uint32_t task_period_us = 100;
constexpr unsigned rounds = 300;
constexpr uint16_t address = 62;
constexpr size_t length = 70;
constexpr int deselected = -1;

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::abort();
    }
}

class RoundBarrier {
public:
    void wait()
    {
        std::unique_lock<std::mutex> guard(mutex_);
        const unsigned current_round = round_;
        if (++arrived_ == 3) {
            arrived_ = 0;
            ++round_;
            ready_.notify_all();
        } else {
            ready_.wait(guard, [&] { return round_ != current_round; });
        }
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    unsigned arrived_ = 0;
    unsigned round_ = 0;
};

struct Chip {
    std::array<uint8_t, EEPROM_CAPACITY> bytes{};
    uint32_t programmed_at = 0;
    unsigned pages_written = 0;
    bool write_enabled = false;
    bool stuck_busy = false;
};

std::array<Chip, 2> chips;
std::atomic<uint32_t> clock_us{UINT32_MAX - 2000};
std::atomic_flag bus_lock = ATOMIC_FLAG_INIT;
thread_local uint8_t core = SPI_CORE_INVALID;
thread_local bool owns_bus = false;
int selected = deselected;
std::array<uint8_t, SPI_MAX_FRAME_BYTES> frame{};
size_t frame_size = 0;
bool overlapped = false;
bool fail_exchange = false;
unsigned aborts = 0;

bool is_busy(const Chip &chip)
{
    return chip.stuck_busy || (chip.pages_written != 0 &&
           static_cast<uint32_t>(SpiPort_NowUs() - chip.programmed_at) < program_us);
}

void complete_frame(Chip &chip)
{
    if (frame_size == 0) {
        return;
    }
    if (frame[0] == 0x06 && !is_busy(chip)) {
        chip.write_enabled = true;
    }
    if (frame[0] == 0x02 && chip.write_enabled && !is_busy(chip)) {
        require(frame_size > 3, "WRITE must carry data");
        const size_t offset = (static_cast<size_t>(frame[1]) << 8) | frame[2];
        require(offset + frame_size - 3 <= chip.bytes.size(), "WRITE out of range");
        require(offset % EEPROM_PAGE_SIZE + frame_size - 3 <= EEPROM_PAGE_SIZE,
                "WRITE wrapped the chip page");
        std::copy_n(frame.begin() + 3, frame_size - 3, chip.bytes.begin() + offset);
        chip.write_enabled = false;
        chip.programmed_at = SpiPort_NowUs();
        ++chip.pages_written;
        overlapped |= is_busy(chips[1 - core]);
    }
}

void run_core(uint8_t cpu, RoundBarrier &barrier)
{
    core = cpu;
    Eeprom eeprom;
    std::array<uint8_t, length> payload{};
    std::fill(payload.begin(), payload.end(), static_cast<uint8_t>(0x50 + cpu));
    require(Eeprom_Init(&eeprom, cpu) == EEPROM_OK, "core initialization failed");
    auto result = Eeprom_BeginWrite(&eeprom, address, payload.data(), payload.size());
    for (unsigned round = 0; round < rounds; ++round) {
        barrier.wait();
        if (result == EEPROM_PENDING) {
            result = Eeprom_Poll(&eeprom);
        }
        barrier.wait();
    }
    require(result == EEPROM_OK, "core write/verify did not complete");
}
} // namespace

extern "C" uint8_t SpiPort_CoreId()
{
    return core;
}

extern "C" uint32_t SpiPort_NowUs()
{
    return clock_us.load();
}

extern "C" SpiResult SpiPort_TryLock()
{
    require(!owns_bus, "same core attempted to take the lock twice");
    if (bus_lock.test_and_set(std::memory_order_acquire)) {
        return SPI_RETRY;
    }
    owns_bus = true;
    return SPI_OK;
}

extern "C" void SpiPort_Unlock()
{
    require(owns_bus && selected == deselected, "unlocked before CS was high");
    owns_bus = false;
    bus_lock.clear(std::memory_order_release);
}

extern "C" void SpiPort_SetCs(uint8_t device, bool active)
{
    require(owns_bus && device == core, "wrong core or CS changed without the lock");
    if (active) {
        require(selected == deselected, "two CS lines asserted");
        selected = device;
        frame_size = 0;
    } else {
        require(selected == device, "deselected the wrong EEPROM");
        complete_frame(chips[device]);
        selected = deselected;
    }
}

extern "C" bool SpiPort_Exchange(const SpiSegment *segments, size_t count)
{
    require(owns_bus && selected == core, "SPI exchange without owning the bus");
    if (fail_exchange) {
        fail_exchange = false;
        return false;
    }
    const auto &chip = chips[core];
    for (size_t s = 0; s < count; ++s) {
        const auto &segment = segments[s];
        for (size_t i = 0; i < segment.length; ++i) {
            require(frame_size < frame.size(), "oversized frame");
            frame[frame_size] = segment.tx != nullptr ? segment.tx[i] : 0xff;
            uint8_t reply = 0xff;
            if (frame[0] == 0x05 && frame_size > 0) {
                reply = static_cast<uint8_t>((is_busy(chip) ? 1 : 0) |
                                            (chip.write_enabled ? 2 : 0));
            }
            if (frame[0] == 0x03 && frame_size >= 3) {
                require(!is_busy(chip), "READ while WIP was set");
                const size_t offset = (static_cast<size_t>(frame[1]) << 8) | frame[2];
                reply = chip.bytes.at(offset + frame_size - 3);
            }
            if (segment.rx != nullptr) {
                segment.rx[i] = reply;
            }
            ++frame_size;
        }
    }
    return true;
}

extern "C" void SpiPort_AbortAndIdle()
{
    require(owns_bus && selected == core, "abort without owning the bus");
    ++aborts;
    frame_size = 0;
}

int main()
{
    for (auto &chip : chips) {
        chip.bytes.fill(0xff);
    }
    RoundBarrier barrier;
    std::thread cpu0(run_core, SPI_CORE0, std::ref(barrier));
    std::thread cpu1(run_core, SPI_CORE1, std::ref(barrier));
    for (unsigned round = 0; round < rounds; ++round) {
        clock_us += task_period_us;
        barrier.wait();
        barrier.wait();
    }
    cpu0.join();
    cpu1.join();

    require(overlapped, "the EEPROM programming windows did not overlap");
    for (uint8_t device = SPI_CORE0; device <= SPI_CORE1; ++device) {
        const auto &chip = chips[device];
        require(chip.pages_written == 3, "70 bytes at address 62 must span three pages");
        require(chip.bytes[address - 1] == 0xff &&
                chip.bytes[address + length] == 0xff, "neighbor data changed");
    }

    core = SPI_CORE0;
    Eeprom device;
    require(Eeprom_Init(&device, SPI_CORE0) == EEPROM_OK, "core 0 initialization failed");
    const uint8_t rdsr = 0x05;
    const SpiSegment segment = {&rdsr, nullptr, 1};
    require(SpiPort_TryLock() == SPI_OK, "test setup could not take the bus");
    std::thread contender([&] {
        core = SPI_CORE1;
        require(SharedSpi_Transfer(&segment, 1) == SPI_RETRY, "contender failed to defer");
        require(Eeprom_Poll(&device) == EEPROM_WRONG_CORE, "core 1 used EEPROM0 context");
    });
    contender.join();
    SpiPort_Unlock();

    uint8_t byte = 0;
    fail_exchange = true;
    require(Eeprom_Read(&device, address, &byte, 1) == EEPROM_IO_ERROR && aborts == 1,
            "transfer fault did not abort");
    require(Eeprom_Read(&device, address, &byte, 1) == EEPROM_OK && byte == 0x50,
            "transfer did not recover after abort");
    require(Eeprom_Read(&device, EEPROM_CAPACITY - 1, &byte, 2) == EEPROM_INVALID,
            "out-of-range read was accepted");

    chips[0].stuck_busy = true;
    require(Eeprom_BeginWrite(&device, address, &byte, 1) == EEPROM_PENDING,
            "could not start busy-device case");
    require(Eeprom_Poll(&device) == EEPROM_PENDING, "busy chip was treated as ready");
    clock_us += 6000;
    require(Eeprom_Poll(&device) == EEPROM_TIMEOUT, "busy device did not time out");
    chips[0].stuck_busy = false;
    require(Eeprom_Read(&device, address, &byte, 1) == EEPROM_OK,
            "chip remained unusable after WIP cleared");

    std::puts("EEPROM0 and EEPROM1 verified. Their 5 ms programming windows overlapped.");
}
