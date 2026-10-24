#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

struct PageTableEntry {
    bool valid = false;
    int frame = -1;
    bool dirty = false;
};

struct ProcessMemoryInfo {
    uint64_t pid = 0;
    uint64_t sizeBytes = 0;
    uint64_t pageCount = 0;
    uint64_t residentPages = 0;
};

struct MemoryStats {
    uint64_t totalBytes = 0;
    uint64_t frameSize = 0;
    uint64_t totalFrames = 0;
    uint64_t usedFrames = 0;
    uint64_t usedBytes = 0;
    uint64_t freeBytes = 0;
    uint64_t allocatedBytes = 0;
    uint64_t pagedIn = 0;
    uint64_t pagedOut = 0;
    std::vector<ProcessMemoryInfo> processes;
};

// Simulated physical memory with demand paging and an LRU replacement policy.
// Every process owns a virtual address space of sizeBytes; pages are copied
// into physical frames only when they are referenced.
class MemoryManager {
public:
    MemoryManager(uint64_t totalBytes, uint64_t frameSize,
                  std::string backingStorePath);
    ~MemoryManager();

    MemoryManager(const MemoryManager&) = delete;
    MemoryManager& operator=(const MemoryManager&) = delete;

    bool ok() const { return m_ok; }
    const std::string& error() const { return m_error; }
    const std::string& backingStorePath() const { return m_backingPath; }

    bool createProcess(uint64_t pid, uint64_t sizeBytes, std::string& error);
    void destroyProcess(uint64_t pid);

    bool ensurePage(uint64_t pid, uint64_t page, uint64_t tick);

    bool readWord(uint64_t pid, uint64_t address, uint16_t& out) const;
    bool writeWord(uint64_t pid, uint64_t address, uint16_t value);

    // Page-fault-aware word access. Each byte's page is brought in on demand,
    // so a cross-page word still works when only one physical frame exists.
    bool readWordFaulting(uint64_t pid, uint64_t address, uint64_t tick,
                          uint16_t& out);
    bool writeWordFaulting(uint64_t pid, uint64_t address, uint64_t tick,
                           uint16_t value);

    uint64_t frameSize() const { return m_frameSize; }
    uint64_t totalBytes() const { return m_totalBytes; }
    uint64_t pageCountFor(uint64_t sizeBytes) const;

    // Flushes buffered backing-store writes. Called once per scheduler tick so
    // eviction never performs synchronous disk I/O under the scheduler lock.
    void flushBacking();

    MemoryStats stats() const;

private:
    struct Frame {
        bool used = false;
        uint64_t pid = 0;
        uint64_t page = 0;
        bool dirty = false;
        uint64_t lastUsed = 0;
        std::vector<uint8_t> bytes;
    };

    struct ProcessMemory {
        uint64_t sizeBytes = 0;
        uint64_t pageCount = 0;
        std::vector<PageTableEntry> pages;
    };

    PageTableEntry* findPage(uint64_t pid, uint64_t page);
    const PageTableEntry* findPage(uint64_t pid, uint64_t page) const;

    int findFreeFrame() const;
    int selectVictim(uint64_t pid, uint64_t page) const;
    void evictFrame(int frame);
    void loadPage(int frame, uint64_t pid, uint64_t page, uint64_t tick);

    void recordBacking(uint64_t pid, uint64_t page,
                       const std::vector<uint8_t>& bytes);
    bool lookupBacking(uint64_t pid, uint64_t page,
                       std::vector<uint8_t>& out) const;

    uint8_t readByte(uint64_t pid, uint64_t address) const;
    void writeByte(uint64_t pid, uint64_t address, uint8_t value);

    uint64_t m_totalBytes = 0;
    uint64_t m_frameSize = 0;
    size_t m_frameCount = 0;
    uint64_t m_tick = 0;
    uint64_t m_pagedIn = 0;
    uint64_t m_pagedOut = 0;

    std::vector<Frame> m_frames;
    std::unordered_map<uint64_t, ProcessMemory> m_processes;
    std::unordered_map<uint64_t,
        std::unordered_map<uint64_t, std::vector<uint8_t>>> m_backing;

    std::string m_backingPath;
    std::ofstream m_backingFile;
    bool m_ok = false;
    std::string m_error;
};
