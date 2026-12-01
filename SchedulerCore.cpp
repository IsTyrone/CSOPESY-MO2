#include "SchedulerCore.h"
#include "Instruction.h"
#include "Util.h"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <utility>

namespace {

bool validProcessMemory(uint64_t size) {
    return size >= 64 && size <= 65536 && util::isPowerOfTwo(size);
}

// Finished processes keep their logs for report-util/screen -ls. Bound how
// many are retained so a long batch run cannot grow without limit.
constexpr size_t kMaxFinishedHistory = 1000;

} // namespace

SchedulerCore::SchedulerCore(const Config& config, uint64_t seed)
    : m_config(config),
      m_memory(config.maxOverallMem, config.memPerFrame,
               "csopesy-backing-store.txt") {
    if (m_config.numCpu < 1) m_config.numCpu = 1;
    if (m_config.numCpu > 128) m_config.numCpu = 128;
    if (m_config.batchProcessFreq < 1) m_config.batchProcessFreq = 1;
    if (m_config.memPerFrame < 1) m_config.memPerFrame = 1;

    m_cores.resize(static_cast<size_t>(m_config.numCpu));

    if (seed == 0) {
        std::random_device device;
        m_rng.seed(device());
    } else {
        m_rng.seed(seed);
    }
}

void SchedulerCore::tickOnce() {
    std::lock_guard<std::mutex> lock(m_mutex);

    ++m_tickCount;
    preemptExpiredQuantaLocked();

    if (m_batchRunning &&
        m_tickCount % m_config.batchProcessFreq == 0) {
        generateProcessLocked();
    }

    wakeSleepingLocked();
    dispatchLocked();

    m_totalCpuTicks += static_cast<uint64_t>(m_config.numCpu);

    executeLocked();
    pruneFinishedLocked();

    m_memory.flushBacking();
}

void SchedulerCore::preemptExpiredQuantaLocked() {
    if (m_config.scheduler != "rr" || m_config.quantumCycles == 0) return;
    for (Core& slot : m_cores) {
        if (!slot.proc || slot.quantumUsed < m_config.quantumCycles) continue;
        slot.proc->setState(ProcessState::READY);
        slot.proc->setCore(-1);
        m_ready.push_back(std::move(slot.proc));
        slot.quantumUsed = 0;
    }
}

uint64_t SchedulerCore::rollMemorySizeLocked() {
    std::vector<uint64_t> sizes;
    uint64_t value = m_config.minMemPerProc;
    if (value == 0) value = 64;

    while (value <= m_config.maxMemPerProc) {
        sizes.push_back(value);
        if (value > (m_config.maxMemPerProc / 2)) break;
        value *= 2;
    }

    if (sizes.empty()) return m_config.minMemPerProc;

    std::uniform_int_distribution<size_t> pick(0, sizes.size() - 1);
    return sizes[pick(m_rng)];
}

void SchedulerCore::generateProcessLocked() {
    const std::string name = makeBatchNameLocked();
    const uint64_t memorySize = rollMemorySizeLocked();
    Program program = generateProgram(m_config.minIns, m_config.maxIns,
                                      memorySize, m_rng);
    std::string error;
    addProcessLocked(name, std::move(program), memorySize, error);
}

void SchedulerCore::wakeSleepingLocked() {
    for (const auto& process : m_all) {
        if (process->state() == ProcessState::WAITING) {
            if (process->tickSleep()) {
                m_ready.push_back(process);
            } else if (process->finished()) {
                m_memory.destroyProcess(process->id());
            }
        }
    }
}

void SchedulerCore::dispatchLocked() {
    // Limit concurrent dispatch so there is at least one frame per running
    // process. Pages still load on demand and any frame can be evicted.
    const size_t dispatchableCores = std::min(m_cores.size(), m_memory.frameCount());
    for (size_t core = 0; core < dispatchableCores; ++core) {
        Core& slot = m_cores[core];
        if (slot.proc) continue;

        while (!m_ready.empty()) {
            std::shared_ptr<Process> process = m_ready.front();
            m_ready.pop_front();

            if (!process || process->state() != ProcessState::READY) continue;

            process->setState(ProcessState::RUNNING);
            process->setCore(static_cast<int>(core));
            slot.proc = std::move(process);
            slot.quantumUsed = 0;
            break;
        }
    }
}

void SchedulerCore::executeLocked() {
    for (int core = 0; core < m_config.numCpu; ++core) {
        Core& slot = m_cores[static_cast<size_t>(core)];
        if (!slot.proc) {
            ++m_idleCpuTicks;
            continue;
        }

        const std::shared_ptr<Process> process = slot.proc;
        if (process->state() != ProcessState::RUNNING) {
            slot.proc.reset();
            slot.quantumUsed = 0;
            ++m_idleCpuTicks;
            continue;
        }

        const Process::StepResult result =
            process->executeOneTick(core, m_config.delayPerExec,
                                    m_memory, m_tickCount);
        if (result == Process::StepResult::BUSY_WAIT) {
            ++m_busyWaitCpuTicks;
        } else if (result == Process::StepResult::STALLED) {
            ++m_stalledCpuTicks;
        } else {
            ++m_activeCpuTicks;
        }

        if (result == Process::StepResult::FINISHED ||
            result == Process::StepResult::VIOLATED) {
            m_memory.destroyProcess(process->id());
            slot.proc.reset();
            slot.quantumUsed = 0;
            continue;
        }

        if (result == Process::StepResult::SLEPT) {
            slot.proc.reset();
            slot.quantumUsed = 0;
            continue;
        }

        ++slot.quantumUsed;
    }
}

bool SchedulerCore::createProcess(const std::string& rawName,
                                  uint64_t memorySize,
                                  std::string& error) {
    std::lock_guard<std::mutex> lock(m_mutex);

    const std::string name = util::trim(rawName);
    if (name.empty()) {
        error = "Process name cannot be empty.";
        return false;
    }
    if (m_byName.find(name) != m_byName.end()) {
        error = "Process '" + name + "' already exists.";
        return false;
    }
    if (!validProcessMemory(memorySize)) {
        error = "invalid memory allocation";
        return false;
    }

    Program program = generateProgram(m_config.minIns, m_config.maxIns,
                                      memorySize, m_rng);
    return addProcessLocked(name, std::move(program), memorySize, error);
}

bool SchedulerCore::createProcess(const std::string& name,
                                  std::string& error) {
    return createProcess(name, 256, error);
}

bool SchedulerCore::createProcessWithProgram(const std::string& rawName,
                                             uint64_t memorySize,
                                             const std::string& instructions,
                                             std::string& error) {
    std::lock_guard<std::mutex> lock(m_mutex);

    const std::string name = util::trim(rawName);
    if (name.empty()) {
        error = "Process name cannot be empty.";
        return false;
    }
    if (m_byName.find(name) != m_byName.end()) {
        error = "Process '" + name + "' already exists.";
        return false;
    }
    if (!validProcessMemory(memorySize)) {
        error = "invalid memory allocation";
        return false;
    }

    Program program = parseUserProgram(instructions, memorySize, error);
    if (program.code.empty()) {
        if (error.empty()) error = "invalid command";
        return false;
    }

    return addProcessLocked(name, std::move(program), memorySize, error);
}

bool SchedulerCore::addProcess(const std::string& rawName, Program program,
                               uint64_t memorySize, std::string& error) {
    std::lock_guard<std::mutex> lock(m_mutex);
    return addProcessLocked(util::trim(rawName), std::move(program),
                            memorySize, error);
}

bool SchedulerCore::addProcess(const std::string& name, Program program,
                               std::string& error) {
    return addProcess(name, std::move(program), 256, error);
}

bool SchedulerCore::addProcessLocked(const std::string& name, Program program,
                                     uint64_t memorySize,
                                     std::string& error) {
    if (name.empty()) {
        error = "Process name cannot be empty.";
        return false;
    }
    if (m_byName.find(name) != m_byName.end()) {
        error = "Process '" + name + "' already exists.";
        return false;
    }
    if (program.code.empty()) {
        error = "Program has no instructions.";
        return false;
    }
    if (!validProcessMemory(memorySize)) {
        error = "invalid memory allocation";
        return false;
    }
    if (program.totalLines == 0) {
        program.totalLines = static_cast<uint64_t>(program.code.size());
    }

    const uint64_t id = m_nextId++;
    std::string memoryError;
    if (!m_memory.createProcess(id, memorySize, memoryError)) {
        error = memoryError;
        return false;
    }

    const uint64_t pageCount = m_memory.pageCountFor(memorySize);
    auto process = std::make_shared<Process>(
        id, name, std::move(program), memorySize, pageCount);

    m_all.push_back(process);
    m_byName.emplace(name, process);
    m_ready.push_back(process);
    return true;
}

bool SchedulerCore::hasName(const std::string& name) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_byName.find(name) != m_byName.end();
}

bool SchedulerCore::isActive(const std::string& name) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_byName.find(name);
    return it != m_byName.end() &&
           it->second->state() != ProcessState::FINISHED;
}

ProcessView SchedulerCore::getProcessView(const std::string& name) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    ProcessView view;
    const auto it = m_byName.find(name);
    if (it == m_byName.end()) return view;

    view.found = true;
    view.process = it->second->snapshot();
    return view;
}

SystemSnapshot SchedulerCore::snapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);

    SystemSnapshot snap;
    snap.numCpu = m_config.numCpu;
    snap.tickCount = m_tickCount;
    snap.idleCpuTicks = m_idleCpuTicks;
    snap.activeCpuTicks = m_activeCpuTicks;
    snap.busyWaitCpuTicks = m_busyWaitCpuTicks;
    snap.stalledCpuTicks = m_stalledCpuTicks;
    snap.totalCpuTicks = m_totalCpuTicks;
    snap.memory = m_memory.stats();

    int used = 0;
    for (const Core& core : m_cores) {
        if (core.proc) ++used;
    }
    snap.coresUsed = used;
    snap.coresAvailable = m_config.numCpu - used;
    snap.cpuUtilization = m_config.numCpu > 0
                              ? (used * 100) / m_config.numCpu
                              : 0;

    for (const auto& process : m_all) {
        if (process->state() == ProcessState::FINISHED) {
            FinishedProcessInfo info;
            info.id = process->id();
            info.name = process->name();
            info.startTime = process->startTime();
            info.finishTime = process->finishTime();
            info.linesOfCode = process->linesOfCode();
            info.memorySize = process->memorySize();
            info.pageCount = process->pageCount();
            info.termination = process->termination();
            snap.finished.push_back(std::move(info));
        } else {
            ActiveProcessInfo info;
            info.id = process->id();
            info.name = process->name();
            info.state = process->state();
            info.startTime = process->startTime();
            info.core = process->core();
            info.currentLine = process->currentLineNumber();
            info.linesOfCode = process->linesOfCode();
            info.memorySize = process->memorySize();
            info.pageCount = process->pageCount();
            snap.active.push_back(std::move(info));
        }
    }

    std::sort(snap.active.begin(), snap.active.end(),
              [](const ActiveProcessInfo& a, const ActiveProcessInfo& b) {
                  return a.id < b.id;
              });
    std::sort(snap.finished.begin(), snap.finished.end(),
              [](const FinishedProcessInfo& a, const FinishedProcessInfo& b) {
                  return a.id < b.id;
              });

    return snap;
}

void SchedulerCore::startBatch() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_batchRunning = true;
}

void SchedulerCore::stopBatch() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_batchRunning = false;
}

bool SchedulerCore::isBatchRunning() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_batchRunning;
}

uint64_t SchedulerCore::tickCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_tickCount;
}

void SchedulerCore::pruneFinishedLocked() {
    size_t finished = 0;
    for (const auto& process : m_all) {
        if (process->state() == ProcessState::FINISHED) ++finished;
    }
    if (finished <= kMaxFinishedHistory) return;

    size_t toRemove = finished - kMaxFinishedHistory;
    auto it = m_all.begin();
    while (it != m_all.end() && toRemove > 0) {
        if ((*it)->state() == ProcessState::FINISHED) {
            m_byName.erase((*it)->name());
            it = m_all.erase(it);
            --toRemove;
        } else {
            ++it;
        }
    }
}

std::string SchedulerCore::makeBatchNameLocked() {
    for (;;) {
        std::ostringstream name;
        name << 'p' << std::setw(2) << std::setfill('0') << m_nextProcessNumber++;
        const std::string candidate = name.str();
        if (m_byName.find(candidate) == m_byName.end()) {
            return candidate;
        }
    }
}
