#include "Process.h"
#include "Util.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace {
constexpr size_t kMaxLogs = 100;
constexpr uint16_t kMaxVariables = 32;
constexpr uint64_t kVirtualAddressSpace = 65536;
} // namespace

Process::Process(uint64_t id, std::string name, Program program,
                 uint64_t memorySize, uint64_t pageCount)
    : m_id(id),
      m_name(std::move(name)),
      m_program(std::move(program)),
      m_memorySize(memorySize),
      m_pageCount(pageCount),
      m_startTime(std::chrono::system_clock::now()) {
    m_totalLines = m_program.totalLines;
    if (m_totalLines == 0) {
        m_totalLines = static_cast<uint64_t>(m_program.code.size());
    }
}

const Instruction* Process::currentInstruction() const {
    if (!m_loops.empty()) {
        const LoopFrame& frame = m_loops.back();
        if (frame.body && frame.index < frame.body->size()) {
            return &(*frame.body)[frame.index];
        }
    }

    if (m_program.code.empty()) return nullptr;
    if (m_pc >= m_program.code.size()) return nullptr;
    return &m_program.code[m_pc];
}

const Instruction* Process::currentInstruction() {
    return static_cast<const Process*>(this)->currentInstruction();
}

Process::StepResult Process::executeOneTick(int core, uint64_t delayPerExec,
                                            MemoryManager& memory,
                                            uint64_t tick) {
    m_tick = tick;

    if (m_state == ProcessState::FINISHED) return StepResult::FINISHED;

    // Busy-wait: the process stays on the core but does not advance its PC.
    if (m_delayRemaining > 0) {
        --m_delayRemaining;
        return StepResult::BUSY_WAIT;
    }

    const Instruction* ins = currentInstruction();
    if (!ins) {
        finalize();
        return StepResult::FINISHED;
    }

    // Address validation happens before any memory is touched.
    if (ins->op == Op::READ || ins->op == Op::WRITE) {
        const std::string& token = (ins->op == Op::READ) ? ins->b : ins->a;
        uint64_t address = 0;
        if (!util::parseHexU64(token, address)) {
            markViolation(token);
            return StepResult::VIOLATED;
        }
        // Each process owns a 64 KiB (uint16-addressable) virtual address
        // space; pages are faulted in on demand from the backing store.
        if (address > kVirtualAddressSpace - 2) {
            markViolation(token);
            return StepResult::VIOLATED;
        }
    }

    // Demand paging happens inside the memory helpers, per byte. This keeps
    // cross-page word accesses correct even when max-overall-mem is one frame.
    switch (ins->op) {
    case Op::PRINT: {
        std::string message;
        if (ins->b.empty()) {
            message = ins->a.empty() ? ("Hello world from " + m_name + "!") : ins->a;
        } else {
            message = ins->a + std::to_string(resolveOperand(ins->b, memory, tick));
        }
        appendLog(core, message);

        completeCurrentInstruction();
        if (m_state == ProcessState::FINISHED) return StepResult::FINISHED;
        m_delayRemaining = delayPerExec;
        return StepResult::RUNNING;
    }

    case Op::DECLARE: {
        writeVariable(ins->a, resolveOperand(ins->b, memory, tick), memory, tick);

        completeCurrentInstruction();
        if (m_state == ProcessState::FINISHED) return StepResult::FINISHED;
        m_delayRemaining = delayPerExec;
        return StepResult::RUNNING;
    }

    case Op::ADD:
    case Op::SUBTRACT: {
        const uint16_t lhs = resolveOperand(ins->b, memory, tick);
        const uint16_t rhs = resolveOperand(ins->c, memory, tick);

        uint16_t result = 0;
        if (ins->op == Op::ADD) {
            result = util::clampU16(static_cast<uint64_t>(lhs) + rhs);
        } else {
            result = lhs <= rhs ? 0 : static_cast<uint16_t>(lhs - rhs);
        }
        writeVariable(ins->a, result, memory, tick);

        completeCurrentInstruction();
        if (m_state == ProcessState::FINISHED) return StepResult::FINISHED;
        m_delayRemaining = delayPerExec;
        return StepResult::RUNNING;
    }

    case Op::SLEEP: {
        uint64_t ticks = 0;
        if (!util::parseU64(ins->a, ticks)) {
            ticks = resolveOperand(ins->a, memory, tick);
        }
        completeCurrentInstruction(ticks > 0);
        if (m_state == ProcessState::FINISHED) return StepResult::FINISHED;

        m_state = ProcessState::WAITING;
        m_sleepRemaining = ticks;
        m_core = -1;
        m_delayRemaining = 0;
        return StepResult::SLEPT;
    }

    case Op::FOR: {
        if (ins->repeats == 0 || ins->body.empty()) {
            completeCurrentInstruction();
            if (m_state == ProcessState::FINISHED) return StepResult::FINISHED;
            m_delayRemaining = delayPerExec;
            return StepResult::RUNNING;
        }

        LoopFrame frame;
        frame.body = &ins->body;
        frame.index = 0;
        frame.remaining = ins->repeats;
        m_loops.push_back(frame);

        m_delayRemaining = delayPerExec;
        return StepResult::RUNNING;
    }

    case Op::READ: {
        uint64_t address = 0;
        util::parseHexU64(ins->b, address);

        uint16_t value = 0;
        if (!memory.readWordFaulting(m_id, address, tick, value)) {
            return StepResult::STALLED;
        }
        writeVariable(ins->a, value, memory, tick);

        completeCurrentInstruction();
        if (m_state == ProcessState::FINISHED) return StepResult::FINISHED;
        m_delayRemaining = delayPerExec;
        return StepResult::RUNNING;
    }

    case Op::WRITE: {
        uint64_t address = 0;
        util::parseHexU64(ins->a, address);
        const uint16_t value = resolveOperand(ins->b, memory, tick);

        if (!memory.writeWordFaulting(m_id, address, tick, value)) {
            return StepResult::STALLED;
        }

        completeCurrentInstruction();
        if (m_state == ProcessState::FINISHED) return StepResult::FINISHED;
        m_delayRemaining = delayPerExec;
        return StepResult::RUNNING;
    }
    }

    finalize();
    return StepResult::FINISHED;
}

bool Process::tickSleep() {
    if (m_state != ProcessState::WAITING) return false;

    if (m_sleepRemaining > 0) --m_sleepRemaining;
    if (m_sleepRemaining == 0) {
        if (m_linesCompleted >= m_totalLines) {
            finalize();
            return false;
        }
        m_state = ProcessState::READY;
        return true;
    }
    return false;
}

void Process::completeCurrentInstruction(bool deferFinish) {
    if (!m_loops.empty()) {
        LoopFrame& frame = m_loops.back();
        if (!frame.body) {
            m_loops.pop_back();
            completeCurrentInstruction(deferFinish);
            return;
        }

        ++frame.index;
        if (frame.index < frame.body->size()) return;

        if (frame.remaining > 1) {
            --frame.remaining;
            frame.index = 0;
            return;
        }

        // The FOR statement itself is now complete.
        m_loops.pop_back();
        completeCurrentInstruction(deferFinish);
        return;
    }

    ++m_linesCompleted;
    ++m_pc;

    if (m_linesCompleted >= m_totalLines) {
        if (!deferFinish) finalize();
        return;
    }

    if (m_program.code.empty()) {
        finalize();
        return;
    }

    if (m_pc >= m_program.code.size()) {
        m_pc = 0;
    }
}

uint16_t Process::resolveOperand(const std::string& token,
                                 MemoryManager& memory,
                                 uint64_t tick) const {
    if (token.empty()) return 0;

    if (util::isDecimalLiteral(token)) {
        uint64_t value = 0;
        if (util::parseU64(token, value)) return util::clampU16(value);
        return 0;
    }

    if (token.size() >= 3 && token[0] == '0' &&
        (token[1] == 'x' || token[1] == 'X')) {
        uint64_t value = 0;
        if (util::parseHexU64(token, value)) return util::clampU16(value);
        return 0;
    }

    return readVariable(token, memory, tick);
}

uint16_t Process::readVariable(const std::string& name,
                               MemoryManager& memory,
                               uint64_t tick) const {
    const auto it = m_symbolSlots.find(name);
    if (it == m_symbolSlots.end()) return 0;

    uint16_t value = 0;
    if (!memory.readWordFaulting(
            m_id, static_cast<uint64_t>(it->second) * 2, tick, value)) {
        return 0;
    }
    return value;
}

void Process::writeVariable(const std::string& name, uint16_t value,
                            MemoryManager& memory, uint64_t tick) {
    auto it = m_symbolSlots.find(name);
    if (it == m_symbolSlots.end()) {
        if (m_nextSlot >= kMaxVariables) {
            // Symbol table is full: declaration instructions are ignored.
            return;
        }
        const uint16_t slot = m_nextSlot++;
        it = m_symbolSlots.emplace(name, slot).first;
    }

    memory.writeWordFaulting(
        m_id, static_cast<uint64_t>(it->second) * 2, tick, value);
}

uint16_t Process::variable(const std::string& name,
                           MemoryManager& memory) const {
    return readVariable(name, memory, m_tick);
}

uint64_t Process::currentLineNumber() const {
    if (m_totalLines == 0) return 0;
    if (m_state == ProcessState::FINISHED) return m_totalLines;
    return std::min<uint64_t>(m_linesCompleted + 1, m_totalLines);
}

void Process::appendLog(int core, const std::string& message) {
    std::string line = "(" + util::formatTimestamp(std::chrono::system_clock::now()) +
                       ") Core:" + std::to_string(core) + " \"" + message + "\"";
    m_logs.push_back(std::move(line));
    if (m_logs.size() > kMaxLogs) {
        m_logs.pop_front();
    }
}

void Process::markViolation(const std::string& addressToken) {
    m_termination = Termination::VIOLATION;
    // Echo the address exactly as the instruction wrote it so the violation
    // message matches what the user supplied (case included).
    const std::string token = util::trim(addressToken);
    m_violationAddress = token.empty() ? "0x0" : token;
    m_violationTime = std::chrono::system_clock::now();
    finalize(Termination::VIOLATION);
}

void Process::finalize(Termination reason) {
    if (m_state == ProcessState::FINISHED) return;

    m_state = ProcessState::FINISHED;
    m_core = -1;
    m_finishTime = std::chrono::system_clock::now();
    m_delayRemaining = 0;
    m_sleepRemaining = 0;
    m_pc = 0;
    // Keep m_symbolSlots so a finished process's variables stay inspectable
    // for tests and debugging. The program body itself is released.
    m_loops.clear();
    m_program.code.clear();
    m_program.code.shrink_to_fit();

    if (reason == Termination::VIOLATION) {
        m_termination = Termination::VIOLATION;
    } else if (m_termination == Termination::NONE) {
        m_termination = Termination::COMPLETED;
    }
}

ProcessSnapshot Process::snapshot() const {
    ProcessSnapshot snap;
    snap.id = m_id;
    snap.name = m_name;
    snap.state = m_state;
    snap.termination = m_termination;
    snap.startTime = m_startTime;
    snap.finishTime = m_finishTime;
    snap.violationTime = m_violationTime;
    snap.violationAddress = m_violationAddress;
    snap.core = m_core;
    snap.currentLine = currentLineNumber();
    snap.linesOfCode = m_totalLines;
    snap.memorySize = m_memorySize;
    snap.pageCount = m_pageCount;
    snap.logs.assign(m_logs.begin(), m_logs.end());
    return snap;
}
