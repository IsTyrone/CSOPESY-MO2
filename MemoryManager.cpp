#include "MemoryManager.h"

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {

std::string encodeBytes(const std::vector<uint8_t>& bytes) {
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (uint8_t byte : bytes) {
        out << std::setw(2) << static_cast<unsigned>(byte);
    }
    return out.str();
}

} // namespace

MemoryManager::MemoryManager(uint64_t totalBytes, uint64_t frameSize,
                             std::string backingStorePath)
    : m_totalBytes(totalBytes),
      m_frameSize(frameSize),
      m_backingPath(std::move(backingStorePath)) {
    if (m_frameSize == 0) {
        m_error = "mem-per-frame must be greater than zero";
        return;
    }
    if (m_totalBytes < m_frameSize) {
        m_error = "max-overall-mem must be at least one frame";
        return;
    }

    m_frameCount = static_cast<size_t>(m_totalBytes / m_frameSize);
    if (m_frameCount == 0) {
        m_error = "max-overall-mem must be at least one frame";
        return;
    }
    m_totalBytes = static_cast<uint64_t>(m_frameCount) * m_frameSize;

    m_frames.resize(m_frameCount);
    for (Frame& frame : m_frames) {
        frame.bytes.assign(static_cast<size_t>(m_frameSize), 0);
    }

    m_backingFile.open(m_backingPath,
                       std::ios::in | std::ios::out | std::ios::trunc | std::ios::binary);
    if (!m_backingFile.is_open()) {
        m_error = "Could not create " + m_backingPath;
        return;
    }

    m_backingFile << "# CSOPESY backing store\n";
    m_backingFile << "# pid page hex-bytes\n";
    m_backingFile.flush();
    if (!m_backingFile) {
        m_error = "Could not write " + m_backingPath;
        return;
    }
    m_ok = true;
}

MemoryManager::~MemoryManager() {
    if (m_backingFile.is_open()) {
        m_backingFile.flush();
        m_backingFile.close();
    }
}

uint64_t MemoryManager::pageCountFor(uint64_t sizeBytes) const {
    if (m_frameSize == 0) return 0;
    return std::max<uint64_t>(1, (sizeBytes + m_frameSize - 1) / m_frameSize);
}

bool MemoryManager::createProcess(uint64_t pid, uint64_t sizeBytes,
                                  std::string& error) {
    if (sizeBytes == 0) {
        error = "process memory must be greater than zero";
        return false;
    }
    if (m_processes.find(pid) != m_processes.end()) {
        error = "process id already registered";
        return false;
    }

    ProcessMemory memory;
    memory.sizeBytes = sizeBytes;
    memory.pageCount = pageCountFor(sizeBytes);
    // The page table covers the whole 64 KiB virtual address space so any
    // valid uint16 address can be demand-paged.
    memory.pages.resize(static_cast<size_t>(
        std::max<uint64_t>(memory.pageCount, pageCountFor(65536))));

    m_processes.emplace(pid, std::move(memory));
    return true;
}

void MemoryManager::destroyProcess(uint64_t pid) {
    const auto it = m_processes.find(pid);
    if (it == m_processes.end()) return;

    for (const PageTableEntry& page : it->second.pages) {
        if (page.valid && page.frame >= 0 &&
            static_cast<size_t>(page.frame) < m_frames.size()) {
            Frame& frame = m_frames[static_cast<size_t>(page.frame)];
            // Preserve the process's final dirty state in the backing store
            // before the frame is released.
            if (frame.dirty) {
                recordBacking(frame.pid, frame.page, frame.bytes);
            }
            frame.used = false;
            frame.pid = 0;
            frame.page = 0;
            frame.dirty = false;
            frame.lastUsed = 0;
        }
    }

    m_processes.erase(it);

    if (m_backingFile.is_open()) {
        m_backingFile.seekp(0, std::ios::end);
        m_backingFile << "# pid " << pid << " finished\n";
    }
}

PageTableEntry* MemoryManager::findPage(uint64_t pid, uint64_t page) {
    const auto process = m_processes.find(pid);
    if (process == m_processes.end()) return nullptr;
    if (page >= process->second.pages.size()) return nullptr;
    return &process->second.pages[static_cast<size_t>(page)];
}

const PageTableEntry* MemoryManager::findPage(uint64_t pid,
                                              uint64_t page) const {
    const auto process = m_processes.find(pid);
    if (process == m_processes.end()) return nullptr;
    if (page >= process->second.pages.size()) return nullptr;
    return &process->second.pages[static_cast<size_t>(page)];
}

int MemoryManager::findFreeFrame() const {
    for (size_t i = 0; i < m_frames.size(); ++i) {
        if (!m_frames[i].used) return static_cast<int>(i);
    }
    return -1;
}

int MemoryManager::selectVictim(uint64_t pid, uint64_t page) const {
    int victim = -1;
    uint64_t oldest = 0;

    for (size_t i = 0; i < m_frames.size(); ++i) {
        const Frame& frame = m_frames[i];
        if (!frame.used) continue;
        if (frame.pid == pid && frame.page == page) continue;

        if (victim < 0 || frame.lastUsed < oldest) {
            victim = static_cast<int>(i);
            oldest = frame.lastUsed;
        }
    }

    return victim;
}

void MemoryManager::evictFrame(int frame) {
    Frame& slot = m_frames[static_cast<size_t>(frame)];
    if (!slot.used) return;

    if (slot.dirty) {
        recordBacking(slot.pid, slot.page, slot.bytes);
    }

    PageTableEntry* page = findPage(slot.pid, slot.page);
    if (page) {
        page->valid = false;
        page->frame = -1;
        page->dirty = false;
    }

    slot.used = false;
    slot.pid = 0;
    slot.page = 0;
    slot.dirty = false;
    slot.lastUsed = 0;
    ++m_pagedOut;
}

void MemoryManager::loadPage(int frame, uint64_t pid, uint64_t page) {
    PageTableEntry& entry = *findPage(pid, page);
    Frame& slot = m_frames[static_cast<size_t>(frame)];
    if (entry.backingOffset >= 0) {
        readBacking(entry.backingOffset, slot.bytes);
    } else {
        std::fill(slot.bytes.begin(), slot.bytes.end(), 0);
    }

    slot.used = true;
    slot.pid = pid;
    slot.page = page;
    slot.dirty = false;
    slot.lastUsed = ++m_accessOrder;

    entry.valid = true;
    entry.frame = frame;
    entry.dirty = false;

    ++m_pagedIn;
}

bool MemoryManager::ensurePage(uint64_t pid, uint64_t page, uint64_t /*tick*/) {
    PageTableEntry* entry = findPage(pid, page);
    if (!entry) return false;
    if (entry->valid) {
        if (entry->frame >= 0 &&
            static_cast<size_t>(entry->frame) < m_frames.size()) {
            m_frames[static_cast<size_t>(entry->frame)].lastUsed = ++m_accessOrder;
        }
        return true;
    }

    int frame = findFreeFrame();
    if (frame < 0) frame = selectVictim(pid, page);
    if (frame < 0) return false;

    if (m_frames[static_cast<size_t>(frame)].used) {
        evictFrame(frame);
    }

    loadPage(frame, pid, page);
    return true;
}

void MemoryManager::flushBacking() {
    if (m_backingFile.is_open()) {
        m_backingFile.flush();
        if (!m_backingFile) {
            throw std::runtime_error("Could not flush " + m_backingPath);
        }
    }
}

uint8_t MemoryManager::readByte(uint64_t pid, uint64_t address) const {
    const uint64_t pageNumber = address / m_frameSize;
    const uint64_t offset = address % m_frameSize;
    const PageTableEntry* entry = findPage(pid, pageNumber);
    if (!entry || !entry->valid || entry->frame < 0) return 0;

    const size_t frameIndex = static_cast<size_t>(entry->frame);
    if (frameIndex >= m_frames.size()) return 0;

    const Frame& frame = m_frames[frameIndex];
    if (!frame.used || offset >= frame.bytes.size()) return 0;
    return frame.bytes[static_cast<size_t>(offset)];
}

void MemoryManager::writeByte(uint64_t pid, uint64_t address, uint8_t value) {
    const uint64_t pageNumber = address / m_frameSize;
    const uint64_t offset = address % m_frameSize;
    PageTableEntry* entry = findPage(pid, pageNumber);
    if (!entry || !entry->valid || entry->frame < 0) return;

    const size_t frameIndex = static_cast<size_t>(entry->frame);
    if (frameIndex >= m_frames.size()) return;

    Frame& frame = m_frames[frameIndex];
    if (!frame.used || offset >= frame.bytes.size()) return;

    frame.bytes[static_cast<size_t>(offset)] = value;
    frame.dirty = true;
    frame.lastUsed = ++m_accessOrder;
    entry->dirty = true;
}

bool MemoryManager::readWord(uint64_t pid, uint64_t address,
                             uint16_t& out) const {
    if (address + 1 < address) return false;

    const PageTableEntry* low = findPage(pid, address / m_frameSize);
    const PageTableEntry* high = findPage(pid, (address + 1) / m_frameSize);
    if (!low || !high || !low->valid || !high->valid) return false;

    const uint16_t lo = readByte(pid, address);
    const uint16_t hi = readByte(pid, address + 1);
    out = static_cast<uint16_t>(lo | (hi << 8));
    return true;
}

bool MemoryManager::writeWord(uint64_t pid, uint64_t address,
                              uint16_t value) {
    if (address + 1 < address) return false;

    const PageTableEntry* low = findPage(pid, address / m_frameSize);
    const PageTableEntry* high = findPage(pid, (address + 1) / m_frameSize);
    if (!low || !high || !low->valid || !high->valid) return false;

    writeByte(pid, address, static_cast<uint8_t>(value & 0xFF));
    writeByte(pid, address + 1, static_cast<uint8_t>((value >> 8) & 0xFF));
    return true;
}

bool MemoryManager::readWordFaulting(uint64_t pid, uint64_t address,
                                     uint64_t tick, uint16_t& out) {
    if (address + 1 < address) return false;

    if (!ensurePage(pid, address / m_frameSize, tick)) return false;
    const uint16_t lo = readByte(pid, address);

    if (!ensurePage(pid, (address + 1) / m_frameSize, tick)) return false;
    const uint16_t hi = readByte(pid, address + 1);

    out = static_cast<uint16_t>(lo | (hi << 8));
    return true;
}

bool MemoryManager::writeWordFaulting(uint64_t pid, uint64_t address,
                                      uint64_t tick, uint16_t value) {
    if (address + 1 < address) return false;

    if (!ensurePage(pid, address / m_frameSize, tick)) return false;
    writeByte(pid, address, static_cast<uint8_t>(value & 0xFF));

    if (!ensurePage(pid, (address + 1) / m_frameSize, tick)) return false;
    writeByte(pid, address + 1, static_cast<uint8_t>((value >> 8) & 0xFF));
    return true;
}

void MemoryManager::recordBacking(uint64_t pid, uint64_t page,
                                  const std::vector<uint8_t>& bytes) {
    m_backingFile.seekp(0, std::ios::end);
    m_backingFile << pid << ' ' << page << ' ';
    const std::streamoff offset = m_backingFile.tellp();
    m_backingFile << encodeBytes(bytes) << '\n';
    if (!m_backingFile || offset < 0) {
        throw std::runtime_error("Could not write a page to " + m_backingPath);
    }
    findPage(pid, page)->backingOffset = offset;
}

void MemoryManager::readBacking(std::streamoff offset, std::vector<uint8_t>& bytes) {
    std::string hex(bytes.size() * 2, '0');
    // Seeking switches from buffered writes to reads, including within one tick.
    m_backingFile.seekg(offset);
    if (!m_backingFile.read(hex.data(), static_cast<std::streamsize>(hex.size()))) {
        throw std::runtime_error("Could not read a page from " + m_backingPath);
    }

    for (size_t i = 0; i < bytes.size(); ++i) {
        const char* begin = hex.data() + i * 2;
        unsigned value = 0;
        const auto result = std::from_chars(begin, begin + 2, value, 16);
        if (result.ec != std::errc{} || result.ptr != begin + 2) {
            throw std::runtime_error("Invalid page data in " + m_backingPath);
        }
        bytes[i] = static_cast<uint8_t>(value);
    }
}

MemoryStats MemoryManager::stats() const {
    MemoryStats result;
    result.totalBytes = m_totalBytes;
    result.frameSize = m_frameSize;
    result.totalFrames = static_cast<uint64_t>(m_frameCount);

    for (const Frame& frame : m_frames) {
        if (frame.used) ++result.usedFrames;
    }

    result.usedBytes = result.usedFrames * m_frameSize;
    result.freeBytes = result.totalBytes - result.usedBytes;
    result.pagedIn = m_pagedIn;
    result.pagedOut = m_pagedOut;

    result.processes.reserve(m_processes.size());
    for (const auto& pair : m_processes) {
        ProcessMemoryInfo info;
        info.pid = pair.first;
        info.sizeBytes = pair.second.sizeBytes;
        info.pageCount = pair.second.pageCount;
        for (const PageTableEntry& page : pair.second.pages) {
            if (page.valid) ++info.residentPages;
        }
        result.allocatedBytes += info.sizeBytes;
        result.processes.push_back(info);
    }

    std::sort(result.processes.begin(), result.processes.end(),
              [](const ProcessMemoryInfo& a, const ProcessMemoryInfo& b) {
                  return a.pid < b.pid;
              });

    return result;
}
