#include "CommandInterpreter.h"
#include "ConsoleUI.h"
#include "Util.h"

#include <iostream>
#include <sstream>

namespace {

void splitCommand(const std::string& line, std::string& command, std::string& arguments) {
    command = line;
    arguments.clear();

    const auto split = line.find_first_of(" \t");
    if (split != std::string::npos) {
        command = line.substr(0, split);
        arguments = util::trim(line.substr(split + 1));
    }
}

bool parseMemorySize(const std::string& text, uint64_t& size) {
    if (!util::parseU64(text, size)) return false;
    return size >= 64 && size <= 65536 && util::isPowerOfTwo(size);
}

void stripOuterQuotes(std::string& text) {
    const std::string trimmed = util::trim(text);
    if (trimmed.size() >= 2) {
        const char first = trimmed.front();
        const char last = trimmed.back();
        if ((first == '"' && last == '"') || (first == '\'' && last == '\'')) {
            text = trimmed.substr(1, trimmed.size() - 2);
        } else {
            text = trimmed;
        }
    } else {
        text = trimmed;
    }

    // Support shell-style escapes such as PRINT("Result: " + varA) typed
    // as PRINT(\"Result: \" + varA) inside the outer quotes.
    std::string unescaped;
    unescaped.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size() &&
            (text[i + 1] == '"' || text[i + 1] == '\'' || text[i + 1] == '\\')) {
            unescaped += text[++i];
        } else {
            unescaped += text[i];
        }
    }
    text = std::move(unescaped);
}

} // namespace

CommandInterpreter::CommandInterpreter(int tickMs, uint64_t seed)
    : m_tickMs(tickMs),
      m_seed(seed),
      m_developers{
          "Carlo Barreo",
          "Gaibril Kyle",
          "David Javier",
          "Tyrone Lee"
      },
      m_lastUpdated("10-24-2026") {
}

CommandInterpreter::~CommandInterpreter() {
    if (m_scheduler) {
        m_scheduler->stop();
    }
}

bool CommandInterpreter::execute(const std::string& rawLine) {
    m_eof = false;

    const std::string line = util::trim(rawLine);
    if (line.empty()) return false;

    std::string command;
    std::string arguments;
    splitCommand(line, command, arguments);

    const std::string lower = util::toLower(command);

    if (lower == "initialize") {
        handleInitialize();
        return false;
    }

    if (!m_initialized) {
        if (lower == "exit") {
            std::cout << "Goodbye!\n";
            return true;
        }
        std::cout << "Please run 'initialize' first.\n";
        return false;
    }

    if (lower == "exit") {
        if (m_scheduler) m_scheduler->stop();
        std::cout << "Goodbye!\n";
        return true;
    }

    if (lower == "screen") {
        handleScreen(arguments);
        return false;
    }

    if (lower == "scheduler-start" || lower == "scheduler-test") {
        handleSchedulerStart();
        return false;
    }

    if (lower == "scheduler-stop") {
        handleSchedulerStop();
        return false;
    }

    if (lower == "report-util") {
        handleReport();
        return false;
    }

    if (lower == "process-smi") {
        handleProcessSmi();
        return false;
    }

    if (lower == "vmstat") {
        handleVmstat();
        return false;
    }

    if (lower == "help") {
        printHelp();
        return false;
    }

    std::cout << "Command not recognized: " << command
              << ". Type 'help' for available commands.\n";
    return false;
}

void CommandInterpreter::handleInitialize() {
    const bool wasInitialized = m_initialized;
    const ConfigLoadResult result = Config::loadFromFile("config.txt");

    if (!result.ok) {
        std::cout << "Failed to load config.txt:\n";
        for (const std::string& error : result.errors) {
            std::cout << "  - " << error << '\n';
        }
        if (m_initialized) {
            std::cout << "Keeping the current configuration and processes.\n";
        }
        return;
    }

    for (const std::string& warning : result.warnings) {
        std::cout << "Warning: " << warning << '\n';
    }

    if (m_scheduler) {
        m_scheduler->stop();
        m_scheduler.reset();
    }

    m_config = result.config;
    m_scheduler = std::make_unique<Scheduler>(m_config, m_tickMs, m_seed);

    if (!m_scheduler->core().ok()) {
        std::cout << "Failed to initialize the memory manager: "
                  << m_scheduler->core().memoryError() << '\n';
        m_scheduler.reset();
        m_initialized = false;
        return;
    }

    m_scheduler->start();
    m_initialized = true;

    if (wasInitialized) {
        std::cout << "Reinitialized. All previous processes were cleared.\n";
    }

    std::cout << "Configuration loaded successfully.\n";
    for (const std::string& line : m_config.summary()) {
        std::cout << line << '\n';
    }
    std::cout << "Backing store: " << m_scheduler->core().backingStorePath() << '\n';
    std::cout << "Scheduler started (tick = " << m_tickMs << " ms).\n";
}

void CommandInterpreter::handleScreen(const std::string& rawArguments) {
    std::istringstream arguments(rawArguments);
    std::string flag;
    arguments >> flag;

    if (flag.empty()) {
        std::cout << "Usage: screen -ls | screen -s <name> <memory> | "
                     "screen -c <name> <memory> \"<instructions>\" | "
                     "screen -r <name>\n";
        return;
    }

    if (flag == "-ls") {
        ConsoleUI::printLines(
            ConsoleUI::formatSystemList(m_scheduler->core().snapshot()));
        return;
    }

    if (flag == "-s") {
        std::string name;
        std::string sizeText;
        std::string extra;
        if (!(arguments >> name)) {
            std::cout << "Usage: screen -s <name> [memory]\n";
            return;
        }
        if (!(arguments >> sizeText)) {
            sizeText = std::to_string(m_config.minMemPerProc);
        }
        if (arguments >> extra) {
            std::cout << "Usage: screen -s <name> <memory>\n";
            return;
        }

        uint64_t memorySize = 0;
        if (!parseMemorySize(sizeText, memorySize)) {
            std::cout << "invalid memory allocation\n";
            return;
        }

        std::string error;
        if (!m_scheduler->core().createProcess(name, memorySize, error)) {
            std::cout << error << '\n';
            return;
        }

        attachToProcess(name);
        return;
    }

    if (flag == "-c") {
        std::string name;
        if (!(arguments >> name)) {
            std::cout << "invalid command\n";
            return;
        }

        std::string rest;
        std::getline(arguments, rest);
        rest = util::trim(rest);

        // The memory size is optional: `screen -c <name> "<instructions>"`
        // falls back to min-mem-per-proc from config.txt.
        uint64_t memorySize = m_config.minMemPerProc;
        std::string instructions;
        if (!rest.empty() && rest.front() != '"' && rest.front() != '\'') {
            const auto split = rest.find_first_of(" \t");
            const std::string sizeText = rest.substr(0, split);
            if (!parseMemorySize(sizeText, memorySize)) {
                std::cout << "invalid memory allocation\n";
                return;
            }
            instructions = split == std::string::npos ? std::string()
                                                       : rest.substr(split + 1);
        } else {
            instructions = rest;
        }
        if (!parseMemorySize(std::to_string(memorySize), memorySize)) {
            std::cout << "invalid memory allocation\n";
            return;
        }

        stripOuterQuotes(instructions);
        if (instructions.empty()) {
            std::cout << "invalid command\n";
            return;
        }

        std::string error;
        if (!m_scheduler->core().createProcessWithProgram(
                name, memorySize, instructions, error)) {
            std::cout << error << '\n';
            return;
        }

        attachToProcess(name);
        return;
    }

    if (flag == "-r") {
        std::string remainder;
        std::getline(arguments, remainder);
        const std::string name = util::trim(remainder);
        if (name.empty()) {
            std::cout << "Usage: screen -r <name>\n";
            return;
        }

        const ProcessView view = m_scheduler->core().getProcessView(name);
        if (!view.found) {
            std::cout << "Process " << name << " not found.\n";
            return;
        }
        if (view.process.termination == Termination::VIOLATION) {
            std::cout << ConsoleUI::formatViolation(view.process) << '\n';
            return;
        }
        if (view.process.state == ProcessState::FINISHED) {
            // Completed processes keep their output log (memory is already
            // released), so screen -r replays it read-only.
            ConsoleUI::printLines(ConsoleUI::formatProcessView(view.process));
            return;
        }

        attachToProcess(name);
        return;
    }

    std::cout << "Usage: screen -ls | screen -s <name> <memory> | "
                 "screen -c <name> <memory> \"<instructions>\" | "
                 "screen -r <name>\n";
}

void CommandInterpreter::attachToProcess(const std::string& name) {
    ProcessView view = m_scheduler->core().getProcessView(name);
    if (!view.found) {
        std::cout << "Process " << name << " not found.\n";
        return;
    }

    ConsoleUI::clear();
    ConsoleUI::printLines(ConsoleUI::formatProcessView(view.process));

    std::string line;
    while (true) {
        ConsoleUI::printScreenPrompt();

        if (!std::getline(std::cin, line)) {
            m_eof = true;
            return;
        }

        const std::string trimmed = util::trim(line);
        if (trimmed.empty()) continue;

        const std::string command = util::toLower(trimmed);

        if (command == "exit") {
            ConsoleUI::clear();
            ConsoleUI::printBanner(m_developers, m_lastUpdated);
            return;
        }

        if (command == "process-smi") {
            const ProcessView updated = m_scheduler->core().getProcessView(name);
            if (!updated.found) {
                std::cout << "Process " << name << " not found.\n";
            } else {
                ConsoleUI::printLines(ConsoleUI::formatProcessView(updated.process));
            }
            continue;
        }

        std::cout << "Unknown command. Available: process-smi, exit.\n";
    }
}

void CommandInterpreter::handleSchedulerStart() {
    if (m_scheduler->core().isBatchRunning()) {
        std::cout << "Scheduler is already generating processes.\n";
        return;
    }

    m_scheduler->core().startBatch();
    std::cout << "Scheduler started: one new process every "
              << m_config.batchProcessFreq << " CPU cycle(s).\n";
}

void CommandInterpreter::handleSchedulerStop() {
    if (!m_scheduler->core().isBatchRunning()) {
        std::cout << "Scheduler is not generating processes.\n";
        return;
    }

    m_scheduler->core().stopBatch();
    std::cout << "Scheduler stopped generating new processes.\n";
}

void CommandInterpreter::handleReport() {
    const SystemSnapshot snapshot = m_scheduler->core().snapshot();
    const std::vector<std::string> lines = ConsoleUI::formatSystemList(snapshot);
    const std::string path = ConsoleUI::absoluteReportPath("csopesy-log.txt");

    std::string error;
    if (ConsoleUI::writeReport(path, lines, error)) {
        std::cout << "Report generated at " << path << "!\n";
    } else {
        std::cout << "Failed to generate report: " << error << '\n';
    }
}

void CommandInterpreter::handleProcessSmi() {
    const SystemSnapshot snapshot = m_scheduler->core().snapshot();
    ConsoleUI::printLines(ConsoleUI::formatProcessSmi(snapshot));
}

void CommandInterpreter::handleVmstat() {
    const SystemSnapshot snapshot = m_scheduler->core().snapshot();
    ConsoleUI::printLines(ConsoleUI::formatVmstat(snapshot));
}

void CommandInterpreter::printHelp() {
    std::cout
        << "Available commands:\n"
        << "  initialize                     Load config.txt and start the scheduler\n"
        << "  screen -ls                     Show CPU utilization and processes\n"
        << "  screen -s <name> <memory>      Create a process and attach to it\n"
        << "  screen -c <name> <memory> \"...\" Create a process with user instructions\n"
        << "  screen -r <name>               Attach to an active process\n"
        << "  scheduler-start                Start generating dummy processes\n"
        << "  scheduler-stop                 Stop generating dummy processes\n"
        << "  process-smi                    Summarized memory/process usage\n"
        << "  vmstat                         Detailed memory and CPU statistics\n"
        << "  report-util                    Save the process report to csopesy-log.txt\n"
        << "  exit                           Terminate the emulator\n";
}
