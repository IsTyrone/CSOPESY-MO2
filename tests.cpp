#include "Config.h"
#include "ConsoleUI.h"
#include "Instruction.h"
#include "MemoryManager.h"
#include "Process.h"
#include "SchedulerCore.h"
#include "Util.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

template <typename A, typename B>
void checkEq(const A& actual, const B& expected, const char* expression, int line) {
    ++g_checks;
    if (!(actual == expected)) {
        std::cerr << "FAIL " << line << ": " << expression
                  << "  expected " << expected << ", got " << actual << '\n';
        ++g_failures;
    }
}

#define CHECK(condition)                                                        \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(condition)) {                                                     \
            std::cerr << "FAIL " << __LINE__ << ": " << #condition << '\n';     \
            ++g_failures;                                                       \
        }                                                                       \
    } while (false)

#define CHECK_EQ(actual, expected) checkEq((actual), (expected), #actual, __LINE__)

Instruction declare(const std::string& var, const std::string& value) {
    Instruction ins;
    ins.op = Op::DECLARE;
    ins.a = var;
    ins.b = value;
    return ins;
}

Instruction add(const std::string& dest, const std::string& lhs, const std::string& rhs) {
    Instruction ins;
    ins.op = Op::ADD;
    ins.a = dest;
    ins.b = lhs;
    ins.c = rhs;
    return ins;
}

Instruction subtract(const std::string& dest, const std::string& lhs, const std::string& rhs) {
    Instruction ins;
    ins.op = Op::SUBTRACT;
    ins.a = dest;
    ins.b = lhs;
    ins.c = rhs;
    return ins;
}

Instruction printDefault() {
    Instruction ins;
    ins.op = Op::PRINT;
    return ins;
}

Instruction printVar(const std::string& prefix, const std::string& var) {
    Instruction ins;
    ins.op = Op::PRINT;
    ins.a = prefix;
    ins.b = var;
    return ins;
}

Instruction printLiteral(const std::string& message) {
    Instruction ins;
    ins.op = Op::PRINT;
    ins.a = message;
    return ins;
}

Instruction sleepFor(const std::string& ticks) {
    Instruction ins;
    ins.op = Op::SLEEP;
    ins.a = ticks;
    return ins;
}

Instruction readIns(const std::string& var, const std::string& address) {
    Instruction ins;
    ins.op = Op::READ;
    ins.a = var;
    ins.b = address;
    return ins;
}

Instruction writeIns(const std::string& address, const std::string& value) {
    Instruction ins;
    ins.op = Op::WRITE;
    ins.a = address;
    ins.b = value;
    return ins;
}

Instruction loop(uint64_t repeats, std::vector<Instruction> body) {
    Instruction ins;
    ins.op = Op::FOR;
    ins.repeats = repeats;
    ins.body = std::move(body);
    return ins;
}

Program program(std::vector<Instruction> code, uint64_t totalLines = 0) {
    Program p;
    p.code = std::move(code);
    p.totalLines = totalLines == 0 ? static_cast<uint64_t>(p.code.size()) : totalLines;
    return p;
}

ConfigLoadResult parseConfig(const std::string& text) {
    std::istringstream in(text);
    return Config::parse(in);
}

struct TestProcess {
    MemoryManager memory;
    Process proc;
    uint64_t tick = 0;

    TestProcess(uint64_t id, std::string name, Program p, uint64_t size = 256)
        : memory(16384, 64, "test-backing-store.txt"),
          proc(id, std::move(name), std::move(p), size, (size + 63) / 64) {
        std::string error;
        memory.createProcess(id, size, error);
    }

    void run(int ticks, uint64_t delay = 0) {
        proc.setState(ProcessState::RUNNING);
        for (int i = 0; i < ticks && !proc.finished(); ++i) {
            proc.executeOneTick(0, delay, memory, ++tick);
        }
    }

    uint16_t var(const std::string& name) {
        return proc.variable(name, memory);
    }
};

Config baseSchedulerConfig() {
    Config cfg;
    cfg.numCpu = 1;
    cfg.scheduler = "fcfs";
    cfg.quantumCycles = 100;
    cfg.batchProcessFreq = 1000;
    cfg.minIns = 1;
    cfg.maxIns = 1;
    cfg.delayPerExec = 0;
    cfg.maxOverallMem = 16384;
    cfg.memPerFrame = 64;
    cfg.minMemPerProc = 64;
    cfg.maxMemPerProc = 256;
    return cfg;
}

void testConfigParsing() {
    const auto valid = parseConfig(
        "num-cpu 2\n"
        "scheduler \"rr\"\n"
        "quantum-cycles 3\n"
        "batch-process-freq 4\n"
        "min-ins 10\n"
        "max-ins 20\n"
        "delay-per-exec 1\n"
        "max-overall-mem 1024\n"
        "mem-per-frame 64\n"
        "min-mem-per-proc 64\n"
        "max-mem-per-proc 256\n");

    CHECK(valid.ok);
    CHECK_EQ(valid.config.numCpu, 2);
    CHECK_EQ(valid.config.scheduler, std::string("rr"));
    CHECK_EQ(valid.config.quantumCycles, static_cast<uint64_t>(3));
    CHECK_EQ(valid.config.batchProcessFreq, static_cast<uint64_t>(4));
    CHECK_EQ(valid.config.minIns, static_cast<uint64_t>(10));
    CHECK_EQ(valid.config.maxIns, static_cast<uint64_t>(20));
    CHECK_EQ(valid.config.delayPerExec, static_cast<uint64_t>(1));
    CHECK_EQ(valid.config.maxOverallMem, static_cast<uint64_t>(1024));
    CHECK_EQ(valid.config.memPerFrame, static_cast<uint64_t>(64));
    CHECK_EQ(valid.config.minMemPerProc, static_cast<uint64_t>(64));
    CHECK_EQ(valid.config.maxMemPerProc, static_cast<uint64_t>(256));

    const auto alias = parseConfig("delays-per-exec 7\n");
    CHECK(alias.ok);
    CHECK_EQ(alias.config.delayPerExec, static_cast<uint64_t>(7));

    const auto comments = parseConfig(
        "num-cpu 3 # three cores\n"
        "scheduler \"fcfs\"\n"
        "quantum-cycles 0\n");
    CHECK(comments.ok);
    CHECK_EQ(comments.config.numCpu, 3);
    CHECK_EQ(comments.config.scheduler, std::string("fcfs"));
    CHECK_EQ(comments.config.quantumCycles, 0ULL);

    const auto defaults = parseConfig("");
    CHECK(defaults.ok);
    CHECK_EQ(defaults.config.numCpu, 4);
    CHECK_EQ(defaults.config.scheduler, std::string("rr"));
    CHECK_EQ(defaults.config.minIns, static_cast<uint64_t>(1000));
    CHECK_EQ(defaults.config.maxIns, static_cast<uint64_t>(2000));
    CHECK_EQ(defaults.config.maxOverallMem, static_cast<uint64_t>(16384));
    CHECK_EQ(defaults.config.memPerFrame, static_cast<uint64_t>(64));
    CHECK_EQ(defaults.config.minMemPerProc, static_cast<uint64_t>(64));
    CHECK_EQ(defaults.config.maxMemPerProc, static_cast<uint64_t>(256));

    const auto unknown = parseConfig("num-cpu 2\nmystery 9\n");
    CHECK(unknown.ok);
    CHECK_EQ(unknown.config.numCpu, 2);
    CHECK_EQ(unknown.warnings.size(), static_cast<size_t>(1));

    const auto maxRange = parseConfig(
        "min-ins 4294967296\n"
        "max-ins 4294967296\n");
    CHECK(maxRange.ok);
    CHECK_EQ(maxRange.config.minIns, static_cast<uint64_t>(4294967296ULL));

    CHECK(!parseConfig("num-cpu 0\n").ok);
    CHECK(!parseConfig("num-cpu 129\n").ok);
    CHECK(!parseConfig("num-cpu abc\n").ok);
    CHECK(!parseConfig("scheduler \"priority\"\n").ok);
    CHECK(!parseConfig("quantum-cycles -1\n").ok);
    CHECK(!parseConfig("quantum-cycles 4294967297\n").ok);
    CHECK(!parseConfig("batch-process-freq 0\n").ok);
    CHECK(!parseConfig("min-ins 0\n").ok);
    CHECK(!parseConfig("min-ins 50\nmax-ins 10\n").ok);
    CHECK(!parseConfig("delay-per-exec 4294967297\n").ok);
    CHECK(!parseConfig("num-cpu\n").ok);

    CHECK(!parseConfig("mem-per-frame 100\n").ok);
    const auto demoMemory = parseConfig(
        "mem-per-frame 32\nmin-mem-per-proc 8\nmax-mem-per-proc 8\n");
    CHECK(demoMemory.ok);
    CHECK_EQ(demoMemory.config.memPerFrame, static_cast<uint64_t>(32));
    CHECK_EQ(demoMemory.config.minMemPerProc, static_cast<uint64_t>(8));
    CHECK_EQ(demoMemory.config.maxMemPerProc, static_cast<uint64_t>(8));
    CHECK(parseConfig("mem-per-frame 8\n").ok);
    CHECK(!parseConfig("mem-per-frame 4\n").ok);
    CHECK(!parseConfig("min-mem-per-proc 4\n").ok);
    CHECK(!parseConfig("min-mem-per-proc 8\nmax-mem-per-proc 4\n").ok);
    CHECK(!parseConfig("min-mem-per-proc 128\nmax-mem-per-proc 64\n").ok);
    CHECK(!parseConfig("min-mem-per-proc 100\n").ok);
    CHECK(!parseConfig("max-overall-mem 32\n").ok);
    CHECK(!parseConfig("max-overall-mem 32\nmem-per-frame 64\n").ok);
    CHECK(!parseConfig("max-overall-mem 1000\n").ok);
    CHECK(!parseConfig("max-overall-mem 131072\n").ok);
    CHECK(!parseConfig("max-overall-mem 1000\nmem-per-frame 64\n").ok);
    CHECK(!parseConfig("max-overall-mem 64\nmem-per-frame 128\n").ok);

    const auto maxMemory = parseConfig("max-overall-mem 65536\nmem-per-frame 64\n");
    CHECK(maxMemory.ok);
    CHECK_EQ(maxMemory.config.maxOverallMem, static_cast<uint64_t>(65536));
    CHECK_EQ(maxMemory.config.memPerFrame, static_cast<uint64_t>(64));
}

void testArithmeticAndPrint() {
    TestProcess process(1, "test", program({
        declare("x", "5"),
        declare("y", "10"),
        add("x", "y", "3"),
        subtract("x", "20", "y"),
        printDefault()
    }));

    process.run(4);
    CHECK(!process.proc.finished());
    CHECK_EQ(static_cast<int>(process.var("x")), 10);
    CHECK_EQ(process.proc.linesCompleted(), static_cast<uint64_t>(4));

    process.run(1);
    CHECK(process.proc.finished());
    CHECK_EQ(process.proc.logs().size(), static_cast<size_t>(1));
    CHECK(process.proc.logs().back().find("Hello world from test!") != std::string::npos);
    CHECK_EQ(process.proc.currentLineNumber(), static_cast<uint64_t>(5));
    CHECK_EQ(process.proc.linesOfCode(), static_cast<uint64_t>(5));
}

void testClamping() {
    TestProcess upper(2, "upper", program({
        declare("x", "70000"),
        add("x", "65535", "1"),
        printDefault()
    }));
    upper.run(2);
    CHECK(!upper.proc.finished());
    CHECK_EQ(static_cast<int>(upper.var("x")), 65535);
    upper.run(1);
    CHECK(upper.proc.finished());

    TestProcess lower(3, "lower", program({
        declare("x", "1"),
        subtract("x", "0", "1"),
        subtract("x", "1", "1"),
        printDefault()
    }));
    lower.run(3);
    CHECK(!lower.proc.finished());
    CHECK_EQ(static_cast<int>(lower.var("x")), 0);
    lower.run(1);
    CHECK(lower.proc.finished());

    TestProcess undeclared(4, "undeclared", program({
        add("x", "unknown", "5"),
        printDefault()
    }));
    undeclared.run(1);
    CHECK(!undeclared.proc.finished());
    CHECK_EQ(static_cast<int>(undeclared.var("x")), 5);
    undeclared.run(1);
    CHECK(undeclared.proc.finished());
}

void testPrintVariants() {
    TestProcess process(5, "printer", program({
        declare("x", "42"),
        printVar("Value from: ", "x"),
        printLiteral("literal message"),
        printDefault()
    }));

    process.run(6);

    CHECK(process.proc.finished());
    CHECK_EQ(process.proc.logs().size(), static_cast<size_t>(3));
    CHECK(process.proc.logs()[0].find("\"Value from: 42\"") != std::string::npos);
    CHECK(process.proc.logs()[1].find("\"literal message\"") != std::string::npos);
    CHECK(process.proc.logs()[2].find("Hello world from printer!") != std::string::npos);
}

void testPrintLiteralOperands() {
    TestProcess process(16, "printer2", program({
        printVar("dec=", "7"),
        printVar("hex=", "0x10"),
        printVar("missing=", "notDeclared")
    }), 256);

    process.run(3);

    CHECK(process.proc.finished());
    CHECK_EQ(process.proc.logs().size(), static_cast<size_t>(3));
    CHECK(process.proc.logs()[0].find("\"dec=7\"") != std::string::npos);
    CHECK(process.proc.logs()[1].find("\"hex=16\"") != std::string::npos);
    CHECK(process.proc.logs()[2].find("\"missing=0\"") != std::string::npos);
}

void testForLoops() {
    TestProcess single(6, "single", program({
        declare("x", "0"),
        loop(3, {add("x", "x", "1")}),
        printDefault()
    }));

    single.run(5);
    CHECK(!single.proc.finished());
    CHECK_EQ(static_cast<int>(single.var("x")), 3);
    single.run(1);
    CHECK(single.proc.finished());
    CHECK_EQ(single.proc.currentLineNumber(), static_cast<uint64_t>(3));

    TestProcess nested(7, "nested", program({
        declare("x", "0"),
        loop(2, {
            loop(2, {add("x", "x", "1")})
        }),
        printDefault()
    }));

    nested.run(8);
    CHECK(!nested.proc.finished());
    CHECK_EQ(static_cast<int>(nested.var("x")), 4);
    nested.run(1);
    CHECK(nested.proc.finished());

    TestProcess triple(8, "triple", program({
        declare("x", "0"),
        loop(2, {
            loop(2, {
                loop(2, {add("x", "x", "1")})
            })
        }),
        printDefault()
    }));

    triple.run(17);
    CHECK(triple.proc.finished());
    CHECK_EQ(static_cast<int>(triple.var("x")), 8);
}

void testTemplateRepeat() {
    TestProcess process(9, "template", program({
        add("x", "x", "1")
    }, 5));

    process.run(4);
    CHECK(!process.proc.finished());
    CHECK_EQ(static_cast<int>(process.var("x")), 4);

    process.run(1);
    CHECK(process.proc.finished());
    CHECK_EQ(process.proc.currentLineNumber(), static_cast<uint64_t>(5));
}

void testLogCap() {
    TestProcess process(10, "logs", program({
        printDefault()
    }, 250));

    process.run(260);

    CHECK(process.proc.finished());
    CHECK_EQ(process.proc.logs().size(), static_cast<size_t>(100));
}

void testProcessSleep() {
    TestProcess process(11, "sleeper", program({
        sleepFor("2"),
        add("x", "x", "1"),
        printDefault()
    }));

    process.proc.setState(ProcessState::RUNNING);
    const auto first = process.proc.executeOneTick(0, 0, process.memory, 1);
    CHECK(first == Process::StepResult::SLEPT);
    CHECK(process.proc.state() == ProcessState::WAITING);
    CHECK_EQ(process.proc.sleepRemaining(), static_cast<uint64_t>(2));
    CHECK_EQ(process.proc.core(), -1);
    CHECK_EQ(process.proc.linesCompleted(), static_cast<uint64_t>(1));

    CHECK(!process.proc.tickSleep());
    CHECK_EQ(process.proc.sleepRemaining(), static_cast<uint64_t>(1));
    CHECK(process.proc.tickSleep());
    CHECK(process.proc.state() == ProcessState::READY);
    CHECK_EQ(process.proc.sleepRemaining(), static_cast<uint64_t>(0));

    process.proc.setState(ProcessState::RUNNING);
    process.proc.executeOneTick(0, 0, process.memory, 2);

    CHECK(!process.proc.finished());
    CHECK_EQ(static_cast<int>(process.var("x")), 1);

    process.proc.executeOneTick(0, 0, process.memory, 3);
    CHECK(process.proc.finished());
}

void testGeneratedProgram() {
    std::mt19937_64 rng(12345);

    const Program small = generateProgram(1, 1, 256, rng);
    CHECK_EQ(small.totalLines, static_cast<uint64_t>(1));
    CHECK_EQ(small.code.size(), static_cast<size_t>(1));

    const Program normal = generateProgram(1000, 1000, 256, rng);
    CHECK_EQ(normal.totalLines, static_cast<uint64_t>(1000));
    CHECK(normal.code.size() <= 128);
    CHECK(!normal.code.empty());
    CHECK(std::any_of(normal.code.begin(), normal.code.end(),
                      [](const Instruction& ins) { return ins.op == Op::PRINT; }));

    bool hasRead = false;
    bool hasWrite = false;
    for (const Instruction& ins : normal.code) {
        uint64_t address = 0;
        if (ins.op == Op::READ) {
            hasRead = true;
            CHECK(util::parseHexU64(ins.b, address));
            CHECK(address < 256);
        } else if (ins.op == Op::WRITE) {
            hasWrite = true;
            CHECK(util::parseHexU64(ins.a, address));
            CHECK(address < 256);
        }
    }
    CHECK(hasRead);
    CHECK(hasWrite);

    const Program huge = generateProgram(4294967296ULL, 4294967296ULL, 256, rng);
    CHECK_EQ(huge.totalLines, static_cast<uint64_t>(4294967296ULL));
    CHECK(huge.code.size() <= 128);
}

void testUserProgramParser() {
    std::string error;
    const std::string sample =
        "DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; "
        "WRITE 0x500 varA; READ varA 0x500; PRINT(\"Result: \" + varA)";

    const Program parsed = parseUserProgram(sample, 4096, error);
    CHECK(error.empty());
    CHECK_EQ(parsed.code.size(), static_cast<size_t>(6));
    CHECK(parsed.code[0].op == Op::DECLARE);
    CHECK_EQ(parsed.code[0].a, std::string("varA"));
    CHECK(parsed.code[3].op == Op::WRITE);
    CHECK_EQ(parsed.code[3].a, std::string("0x500"));
    CHECK_EQ(parsed.code[3].b, std::string("varA"));
    CHECK(parsed.code[4].op == Op::READ);
    CHECK_EQ(parsed.code[4].b, std::string("0x500"));
    CHECK_EQ(parsed.code[5].a, std::string("Result: "));
    CHECK_EQ(parsed.code[5].b, std::string("varA"));

    std::string fifty;
    for (int i = 0; i < 50; ++i) {
        fifty += "DECLARE v" + std::to_string(i) + " 1;";
    }
    CHECK(parseUserProgram(fifty, 256, error).code.size() == 50);
    CHECK(error.empty());

    std::string fiftyOne = fifty + "DECLARE v50 1;";
    CHECK(parseUserProgram(fiftyOne, 256, error).code.empty());
    CHECK_EQ(error, std::string("invalid command"));

    CHECK(parseUserProgram("", 256, error).code.empty());
    CHECK_EQ(error, std::string("invalid command"));
    CHECK(parseUserProgram("FROBULATE x 1", 256, error).code.empty());
    CHECK_EQ(error, std::string("invalid command"));
    CHECK(parseUserProgram("READ x 500", 256, error).code.empty());
    CHECK_EQ(error, std::string("invalid command"));
    CHECK(parseUserProgram("WRITE 0x10", 256, error).code.empty());
    CHECK_EQ(error, std::string("invalid command"));

    const Program printForms = parseUserProgram(
        "PRINT; PRINT \"hello\"; PRINT(\"value \" + x); PRINT(y)", 256, error);
    CHECK(error.empty());
    CHECK_EQ(printForms.code.size(), static_cast<size_t>(4));
    CHECK(printForms.code[0].a.empty());
    CHECK_EQ(printForms.code[1].a, std::string("hello"));
    CHECK_EQ(printForms.code[2].a, std::string("value "));
    CHECK_EQ(printForms.code[2].b, std::string("x"));
    CHECK_EQ(printForms.code[3].b, std::string("y"));
}

void testReadWriteMemory() {
    TestProcess process(12, "rw", program({
        declare("x", "10"),
        writeIns("0x80", "x"),
        readIns("y", "0x80"),
        printVar("Value: ", "y")
    }), 256);

    process.run(4);

    CHECK(process.proc.finished());
    CHECK_EQ(static_cast<int>(process.var("y")), 10);
    CHECK(process.memory.stats().pagedIn > 0);
    CHECK(process.proc.logs().back().find("Value: 10") != std::string::npos);
}

void testMemoryViolation() {
    TestProcess process(13, "bad", program({
        writeIns("0x10000", "1")
    }), 64);

    process.run(1);

    CHECK(process.proc.finished());
    CHECK(process.proc.termination() == Termination::VIOLATION);

    const ProcessSnapshot snapshot = process.proc.snapshot();
    CHECK_EQ(snapshot.violationAddress, std::string("0x10000"));
    const std::string message = ConsoleUI::formatViolation(snapshot);
    CHECK(message.find("Process bad shut down due to memory access violation error") !=
          std::string::npos);
    CHECK(message.find("0x10000 invalid.") != std::string::npos);
}

void testReadViolation() {
    TestProcess process(17, "badread", program({
        readIns("x", "0xFFFFFF")
    }), 64);

    process.run(1);

    CHECK(process.proc.finished());
    CHECK(process.proc.termination() == Termination::VIOLATION);

    const ProcessSnapshot snapshot = process.proc.snapshot();
    CHECK_EQ(snapshot.violationAddress, std::string("0xFFFFFF"));
    const std::string message = ConsoleUI::formatViolation(snapshot);
    CHECK(message.find("0xFFFFFF invalid.") != std::string::npos);
}

void testSymbolTableLimit() {
    std::vector<Instruction> code;
    for (int i = 0; i <= 32; ++i) {
        code.push_back(declare("v" + std::to_string(i), std::to_string(i)));
    }

    TestProcess process(14, "vars", program(std::move(code)), 256);
    process.run(40);

    CHECK(process.proc.finished());
    CHECK_EQ(static_cast<int>(process.var("v31")), 31);
    CHECK_EQ(static_cast<int>(process.var("v32")), 0);
}

void testMemoryManagerBasics() {
    MemoryManager memory(1024, 64, "test-backing-store.txt");
    CHECK(memory.ok());
    CHECK_EQ(memory.frameSize(), static_cast<uint64_t>(64));
    CHECK_EQ(memory.totalBytes(), static_cast<uint64_t>(1024));
    CHECK_EQ(memory.pageCountFor(256), static_cast<uint64_t>(4));
    CHECK_EQ(memory.pageCountFor(64), static_cast<uint64_t>(1));
    CHECK_EQ(memory.pageCountFor(1), static_cast<uint64_t>(1));

    std::string error;
    CHECK(memory.createProcess(1, 256, error));
    CHECK(!memory.createProcess(1, 256, error));

    MemoryStats stats = memory.stats();
    CHECK_EQ(stats.totalBytes, static_cast<uint64_t>(1024));
    CHECK_EQ(stats.totalFrames, static_cast<uint64_t>(16));
    CHECK_EQ(stats.usedBytes, static_cast<uint64_t>(0));
    CHECK_EQ(stats.allocatedBytes, static_cast<uint64_t>(256));
    CHECK_EQ(stats.processes.size(), static_cast<size_t>(1));

    CHECK(memory.ensurePage(1, 0, 1));
    CHECK_EQ(memory.stats().usedBytes, static_cast<uint64_t>(64));
    CHECK_EQ(memory.stats().pagedIn, static_cast<uint64_t>(1));

    CHECK(memory.writeWord(1, 0, 42));
    uint16_t value = 0;
    CHECK(memory.readWord(1, 0, value));
    CHECK_EQ(static_cast<int>(value), 42);

    CHECK(memory.ensurePage(1, 2, 2));
    CHECK_EQ(memory.stats().usedFrames, static_cast<uint64_t>(2));

    memory.destroyProcess(1);
    CHECK_EQ(memory.stats().usedBytes, static_cast<uint64_t>(0));
    CHECK_EQ(memory.stats().processes.size(), static_cast<size_t>(0));
}

void testPageReplacementAndBackingStore() {
    {
        MemoryManager memory(128, 64, "test-backing-store.txt");
        CHECK(memory.ok());

        std::string error;
        CHECK(memory.createProcess(1, 256, error));

        CHECK(memory.ensurePage(1, 0, 1));
        CHECK(memory.writeWord(1, 0, 11));

        CHECK(memory.ensurePage(1, 1, 2));
        CHECK(memory.writeWord(1, 64, 22));

        CHECK(memory.ensurePage(1, 2, 3));
        CHECK_EQ(memory.stats().pagedOut, static_cast<uint64_t>(1));

        CHECK(memory.ensurePage(1, 0, 4));
        CHECK(memory.stats().pagedOut >= 2);

        uint16_t value = 0;
        CHECK(memory.readWord(1, 0, value));
        CHECK_EQ(static_cast<int>(value), 11);

        CHECK(memory.ensurePage(1, 1, 5));
        CHECK(memory.readWord(1, 64, value));
        CHECK_EQ(static_cast<int>(value), 22);

        CHECK(memory.writeWord(1, 64, 33));
        CHECK(memory.ensurePage(1, 2, 6));
        CHECK(memory.ensurePage(1, 3, 7));
        CHECK(memory.ensurePage(1, 1, 8));
        CHECK(memory.readWord(1, 64, value));
        CHECK_EQ(static_cast<int>(value), 33);
    }

    std::ifstream backing("test-backing-store.txt");
    CHECK(backing.is_open());
    const std::string records((std::istreambuf_iterator<char>(backing)),
                              std::istreambuf_iterator<char>());
    CHECK(records.find("\n1 1 1600") != std::string::npos);
    CHECK(records.find("\n1 1 2100") != std::string::npos);
}

void testLruEviction() {
    MemoryManager memory(192, 64, "test-backing-store.txt");
    CHECK(memory.ok());

    std::string error;
    CHECK(memory.createProcess(1, 256, error));

    CHECK(memory.ensurePage(1, 0, 1));
    CHECK(memory.ensurePage(1, 1, 1));
    CHECK(memory.ensurePage(1, 2, 1));

    // Touch page 0 without faulting it. Under LRU this makes page 1 the
    // least-recently-used page; under FIFO page 0 would still be the victim.
    CHECK(memory.ensurePage(1, 0, 1));

    CHECK(memory.ensurePage(1, 3, 1));
    CHECK_EQ(memory.stats().pagedOut, static_cast<uint64_t>(1));

    uint16_t value = 0;
    CHECK(memory.readWord(1, 0, value));       // page 0 survived
    CHECK(!memory.readWord(1, 64, value));     // page 1 was evicted
    CHECK(memory.readWord(1, 128, value));     // page 2 survived
}

void testNonStandardFrameSize() {
    MemoryManager memory(512, 128, "test-backing-store.txt");
    CHECK(memory.ok());
    CHECK_EQ(memory.frameSize(), static_cast<uint64_t>(128));
    CHECK_EQ(memory.pageCountFor(256), static_cast<uint64_t>(2));
    CHECK_EQ(memory.pageCountFor(128), static_cast<uint64_t>(1));

    std::string error;
    CHECK(memory.createProcess(1, 256, error));

    // Address 127 straddles the 128-byte frame boundary.
    CHECK(memory.writeWordFaulting(1, 127, 1, 0xBEEF));

    uint16_t value = 0;
    CHECK(memory.readWordFaulting(1, 127, 2, value));
    CHECK_EQ(static_cast<int>(value), 0xBEEF);
    CHECK_EQ(memory.stats().totalFrames, static_cast<uint64_t>(4));
}

void testSingleFrameCrossPage() {
    MemoryManager memory(64, 64, "test-backing-store.txt");
    CHECK(memory.ok());

    std::string error;
    CHECK(memory.createProcess(1, 256, error));

    // Address 127 spans pages 1 and 2. With one physical frame the manager
    // must fault each byte's page in turn without losing either byte.
    CHECK(memory.writeWordFaulting(1, 127, 1, 0x1234));

    uint16_t value = 0;
    CHECK(memory.readWordFaulting(1, 127, 2, value));
    CHECK_EQ(static_cast<int>(value), 0x1234);
    CHECK(memory.stats().pagedOut >= 1);

    // The same access through a real process on a one-frame system.
    Config cfg = baseSchedulerConfig();
    cfg.maxOverallMem = 64;
    cfg.memPerFrame = 64;

    SchedulerCore core(cfg, 11);
    CHECK(core.addProcess("cross", program({
        writeIns("0x7F", "0x1234"),
        readIns("x", "0x7F"),
        printVar("Cross: ", "x")
    }), 256, error));

    for (int i = 0; i < 5; ++i) core.tickOnce();

    const ProcessView view = core.getProcessView("cross");
    CHECK(view.found);
    CHECK(view.process.state == ProcessState::FINISHED);
    CHECK_EQ(static_cast<int>(view.process.termination),
             static_cast<int>(Termination::COMPLETED));
    CHECK(!view.process.logs.empty());
    CHECK(view.process.logs.back().find("Cross: 4660") != std::string::npos);
}

void testSchedulerWithoutPreemption(const std::string& algorithm, uint64_t quantum) {
    Config cfg = baseSchedulerConfig();
    cfg.scheduler = algorithm;
    cfg.quantumCycles = quantum;

    SchedulerCore core(cfg, 1);
    CHECK_EQ(core.config().quantumCycles, quantum);
    std::string error;

    CHECK(core.addProcess("A", program({
        add("x", "x", "1"),
        add("x", "x", "1")
    }), error));
    CHECK(core.addProcess("B", program({
        add("y", "y", "1"),
        add("y", "y", "1")
    }), error));

    core.tickOnce();
    CHECK(core.getProcessView("A").process.state == ProcessState::RUNNING);
    CHECK(core.getProcessView("B").process.state == ProcessState::READY);

    core.tickOnce();
    CHECK(core.getProcessView("A").process.state == ProcessState::FINISHED);
    CHECK(core.getProcessView("B").process.state == ProcessState::READY);

    core.tickOnce();
    CHECK(core.getProcessView("B").process.state == ProcessState::RUNNING);
    CHECK_EQ(core.getProcessView("B").process.currentLine, static_cast<uint64_t>(2));
}

void testSchedulerRoundRobin() {
    Config cfg = baseSchedulerConfig();
    cfg.scheduler = "rr";
    cfg.quantumCycles = 2;

    SchedulerCore core(cfg, 2);
    std::string error;

    CHECK(core.addProcess("A", program({
        add("x", "x", "1"), add("x", "x", "1"), add("x", "x", "1"),
        add("x", "x", "1"), add("x", "x", "1")
    }), error));
    CHECK(core.addProcess("B", program({
        add("y", "y", "1"), add("y", "y", "1"), add("y", "y", "1"),
        add("y", "y", "1"), add("y", "y", "1")
    }), error));

    core.tickOnce();
    core.tickOnce();
    CHECK(core.getProcessView("A").process.state == ProcessState::RUNNING);
    CHECK_EQ(core.snapshot().coresUsed, 1);
    CHECK_EQ(core.getProcessView("A").process.currentLine, static_cast<uint64_t>(3));

    core.tickOnce();
    core.tickOnce();
    CHECK(core.getProcessView("B").process.state == ProcessState::RUNNING);
    CHECK_EQ(core.snapshot().coresUsed, 1);
    CHECK_EQ(core.getProcessView("A").process.currentLine, static_cast<uint64_t>(3));
    CHECK_EQ(core.getProcessView("B").process.currentLine, static_cast<uint64_t>(3));

    core.tickOnce();
    CHECK_EQ(core.getProcessView("A").process.currentLine, static_cast<uint64_t>(4));
    CHECK_EQ(core.getProcessView("B").process.currentLine, static_cast<uint64_t>(3));
}

void testRoundRobinWithOneFrame() {
    Config cfg = baseSchedulerConfig();
    cfg.numCpu = 16;
    cfg.scheduler = "rr";
    cfg.quantumCycles = 5;
    cfg.delayPerExec = 1;
    cfg.maxOverallMem = 32768;
    cfg.memPerFrame = 32768;

    SchedulerCore core(cfg, 1);
    std::string error;
    const Program work = program({
        writeIns("0x40", "1"), writeIns("0x40", "2"),
        writeIns("0x40", "3"), writeIns("0x40", "4")
    });
    CHECK(core.addProcess("A", work, 32768, error));
    CHECK(core.addProcess("B", work, 32768, error));
    for (int tick = 0; tick < 5; ++tick) core.tickOnce();

    const SystemSnapshot beforeRotation = core.snapshot();
    CHECK_EQ(beforeRotation.coresUsed, 1);
    CHECK_EQ(beforeRotation.coresAvailable, 15);
    CHECK_EQ(beforeRotation.cpuUtilization, 6);
    CHECK_EQ(beforeRotation.idleCpuTicks, 75ULL);
    CHECK_EQ(beforeRotation.memory.usedBytes, 32768ULL);
    CHECK_EQ(beforeRotation.memory.freeBytes, 0ULL);
    CHECK(core.getProcessView("B").process.state == ProcessState::READY);

    core.tickOnce();
    CHECK(core.getProcessView("A").process.state == ProcessState::READY);
    CHECK(core.getProcessView("B").process.state == ProcessState::RUNNING);
    CHECK_EQ(core.snapshot().coresUsed, 1);
    CHECK_EQ(core.snapshot().memory.pagedOut, 1ULL);
}

void testTwoProcessesShareTwoFrames() {
    Config cfg = baseSchedulerConfig();
    cfg.numCpu = 2;
    cfg.maxOverallMem = 512;
    cfg.memPerFrame = 256;

    SchedulerCore core(cfg, 1);
    std::string error;
    const Program work = program({
        writeIns("0x100", "1"), writeIns("0x00", "2"), printDefault()
    });
    CHECK(core.addProcess("A", work, 512, error));
    CHECK(core.addProcess("B", work, 512, error));
    core.tickOnce();
    core.tickOnce();

    const SystemSnapshot snapshot = core.snapshot();
    CHECK_EQ(snapshot.coresUsed, 2);
    CHECK_EQ(snapshot.cpuUtilization, 100);
    CHECK_EQ(snapshot.memory.usedBytes, 512ULL);
    CHECK_EQ(snapshot.memory.allocatedBytes, 1024ULL);
    CHECK_EQ(snapshot.memory.pagedIn, 4ULL);
    CHECK_EQ(snapshot.memory.pagedOut, 2ULL);
}

void testBatchGeneration() {
    Config cfg = baseSchedulerConfig();
    cfg.numCpu = 2;
    cfg.scheduler = "rr";
    cfg.quantumCycles = 5;
    cfg.batchProcessFreq = 2;
    cfg.minIns = 5;
    cfg.maxIns = 5;

    SchedulerCore core(cfg, 3);
    core.startBatch();

    core.tickOnce();
    CHECK(!core.hasName("p01"));

    core.tickOnce();
    CHECK(core.hasName("p01"));

    core.tickOnce();
    CHECK(!core.hasName("p02"));

    core.tickOnce();
    CHECK(core.hasName("p02"));

    core.stopBatch();
    for (int i = 0; i < 10; ++i) core.tickOnce();
    CHECK(!core.hasName("p03"));

    std::string error;
    CHECK(core.createProcess("alpha", error));
    CHECK(!core.createProcess("alpha", error));
    CHECK(!core.createProcess("", error));
    CHECK(core.hasName("alpha"));
    CHECK(core.isActive("alpha"));
}

void testBatchSkipsExistingNames() {
    Config cfg = baseSchedulerConfig();
    cfg.batchProcessFreq = 1;
    cfg.minIns = 2;
    cfg.maxIns = 2;

    SchedulerCore core(cfg, 4);
    std::string error;
    CHECK(core.createProcess("p01", error));

    core.startBatch();
    core.tickOnce();
    CHECK(core.hasName("p02"));
    CHECK(!core.hasName("p01x"));
}

void testBatchMemorySizes() {
    Config cfg = baseSchedulerConfig();
    cfg.batchProcessFreq = 1;
    cfg.minIns = 1;
    cfg.maxIns = 1;
    cfg.minMemPerProc = 64;
    cfg.maxMemPerProc = 256;

    SchedulerCore core(cfg, 9);
    core.startBatch();
    for (int i = 0; i < 8; ++i) core.tickOnce();
    core.stopBatch();

    const SystemSnapshot snapshot = core.snapshot();
    CHECK(!snapshot.finished.empty());
    for (const FinishedProcessInfo& process : snapshot.finished) {
        CHECK(process.memorySize >= 64);
        CHECK(process.memorySize <= 256);
        CHECK(util::isPowerOfTwo(process.memorySize));
    }
    for (const ActiveProcessInfo& process : snapshot.active) {
        CHECK(process.memorySize >= 64);
        CHECK(process.memorySize <= 256);
        CHECK(util::isPowerOfTwo(process.memorySize));
    }
}

void testDemoMemorySizes() {
    const auto demo = parseConfig(
        "max-overall-mem 32768\nmem-per-frame 32\n"
        "min-mem-per-proc 8\nmax-mem-per-proc 8\n"
        "min-ins 1\nmax-ins 1\n");
    CHECK(demo.ok);

    SchedulerCore core(demo.config, 9);
    std::string error;
    CHECK(core.createProcess("small", 8, error));
    CHECK(core.createProcessWithProgram("custom", 8, "DECLARE x 42; PRINT(x)", error));
    core.startBatch();
    core.tickOnce();
    core.stopBatch();
    core.tickOnce();

    const SystemSnapshot snapshot = core.snapshot();
    CHECK_EQ(snapshot.memory.frameSize, static_cast<uint64_t>(32));
    CHECK_EQ(snapshot.finished.size(), static_cast<size_t>(3));
    for (const FinishedProcessInfo& process : snapshot.finished) {
        CHECK_EQ(process.memorySize, static_cast<uint64_t>(8));
    }
}

void testDelay() {
    Config cfg = baseSchedulerConfig();
    cfg.delayPerExec = 2;
    cfg.scheduler = "rr";
    cfg.quantumCycles = 1;

    SchedulerCore core(cfg, 5);
    std::string error;
    CHECK(core.addProcess("slow", program({
        add("x", "x", "1"),
        add("x", "x", "1")
    }), error));

    core.tickOnce();
    CHECK_EQ(core.getProcessView("slow").process.currentLine, static_cast<uint64_t>(2));
    CHECK_EQ(core.snapshot().coresUsed, 1);

    core.tickOnce();
    CHECK_EQ(core.getProcessView("slow").process.currentLine, static_cast<uint64_t>(2));
    CHECK_EQ(core.snapshot().coresUsed, 1);

    core.tickOnce();
    CHECK_EQ(core.getProcessView("slow").process.currentLine, static_cast<uint64_t>(2));

    const SystemSnapshot waiting = core.snapshot();
    CHECK_EQ(waiting.cpuUtilization, 100);
    CHECK_EQ(waiting.activeCpuTicks, 1ULL);
    CHECK_EQ(waiting.busyWaitCpuTicks, 2ULL);
    CHECK_EQ(waiting.idleCpuTicks, 0ULL);
    CHECK_EQ(waiting.totalCpuTicks, 3ULL);

    core.tickOnce();
    CHECK(core.getProcessView("slow").process.state == ProcessState::FINISHED);
    CHECK_EQ(core.snapshot().activeCpuTicks, 2ULL);
    CHECK_EQ(core.snapshot().coresUsed, 0);
}

void testSchedulerSleep() {
    Config cfg = baseSchedulerConfig();
    cfg.scheduler = "fcfs";

    SchedulerCore core(cfg, 6);
    std::string error;
    CHECK(core.addProcess("sleeper", program({
        sleepFor("2"),
        add("x", "x", "1")
    }), error));

    core.tickOnce();
    CHECK(core.getProcessView("sleeper").process.state == ProcessState::WAITING);
    CHECK_EQ(core.snapshot().coresUsed, 0);

    core.tickOnce();
    CHECK(core.getProcessView("sleeper").process.state == ProcessState::WAITING);
    CHECK_EQ(core.snapshot().coresUsed, 0);

    core.tickOnce();
    // Wakes, is dispatched, and executes the final instruction in the same tick.
    CHECK(core.getProcessView("sleeper").process.state == ProcessState::FINISHED);
}

void testFinalSleep() {
    SchedulerCore core(baseSchedulerConfig(), 6);
    std::string error;
    CHECK(core.addProcess("sleeper", program({add("x", "0", "1"), sleepFor("260")}), error));
    core.tickOnce();
    core.tickOnce();
    CHECK(core.getProcessView("sleeper").process.state == ProcessState::WAITING);
    CHECK_EQ(core.snapshot().memory.usedFrames, 1ULL);

    for (int i = 0; i < 259; ++i) core.tickOnce();
    CHECK(core.getProcessView("sleeper").process.state == ProcessState::WAITING);
    core.tickOnce();
    CHECK(core.getProcessView("sleeper").process.state == ProcessState::FINISHED);
    CHECK_EQ(core.snapshot().activeCpuTicks, 2ULL);
    CHECK_EQ(core.snapshot().memory.usedFrames, 0ULL);
}

void testSchedulerMemoryCounters() {
    Config cfg = baseSchedulerConfig();
    cfg.numCpu = 2;
    cfg.minIns = 2;
    cfg.maxIns = 2;

    SchedulerCore core(cfg, 7);
    std::string error;
    CHECK(core.addProcess("memory", program({
        add("x", "x", "1"),
        add("x", "x", "1")
    }), 256, error));

    core.tickOnce();
    const SystemSnapshot snapshot = core.snapshot();

    CHECK_EQ(snapshot.totalCpuTicks, static_cast<uint64_t>(2));
    CHECK_EQ(snapshot.activeCpuTicks + snapshot.idleCpuTicks,
             static_cast<uint64_t>(2));
    CHECK_EQ(snapshot.memory.totalBytes, static_cast<uint64_t>(16384));
    CHECK_EQ(snapshot.memory.allocatedBytes, static_cast<uint64_t>(256));
    CHECK(snapshot.memory.pagedIn > 0);
    CHECK_EQ(snapshot.active.size(), static_cast<size_t>(1));
    CHECK_EQ(snapshot.active[0].memorySize, static_cast<uint64_t>(256));
    CHECK_EQ(snapshot.active[0].pageCount, static_cast<uint64_t>(4));
}

void testSchedulerPageFaults() {
    Config cfg = baseSchedulerConfig();
    cfg.maxOverallMem = 128;
    cfg.memPerFrame = 64;
    cfg.minIns = 4;
    cfg.maxIns = 4;

    SchedulerCore core(cfg, 8);
    std::string error;
    CHECK(core.addProcess("thrash", program({
        writeIns("0x00", "1"),
        writeIns("0x40", "2"),
        writeIns("0x80", "3"),
        readIns("x", "0x00")
    }), 256, error));

    for (int i = 0; i < 6; ++i) core.tickOnce();

    const SystemSnapshot snapshot = core.snapshot();
    CHECK(core.getProcessView("thrash").process.state == ProcessState::FINISHED);
    CHECK(snapshot.memory.pagedOut > 0);
    CHECK(snapshot.memory.pagedIn >= 4);
}

void testSnapshot() {
    Config cfg = baseSchedulerConfig();
    cfg.numCpu = 2;

    SchedulerCore core(cfg, 7);
    std::string error;
    CHECK(core.addProcess("one", program({
        add("x", "x", "1"), add("x", "x", "1"),
        add("x", "x", "1"), add("x", "x", "1")
    }), error));

    core.tickOnce();
    const SystemSnapshot first = core.snapshot();
    CHECK_EQ(first.numCpu, 2);
    CHECK_EQ(first.coresUsed, 1);
    CHECK_EQ(first.coresAvailable, 1);
    CHECK_EQ(first.cpuUtilization, 50);
    CHECK_EQ(first.active.size(), static_cast<size_t>(1));
    CHECK_EQ(first.finished.size(), static_cast<size_t>(0));

    core.tickOnce();
    core.tickOnce();
    core.tickOnce();
    const SystemSnapshot done = core.snapshot();
    CHECK_EQ(done.coresUsed, 0);
    CHECK_EQ(done.active.size(), static_cast<size_t>(0));
    CHECK_EQ(done.finished.size(), static_cast<size_t>(1));
    CHECK_EQ(done.finished[0].name, std::string("one"));
}

bool containsLine(const std::vector<std::string>& lines, const std::string& needle) {
    return std::any_of(lines.begin(), lines.end(), [&needle](const std::string& line) {
        return line.find(needle) != std::string::npos;
    });
}

void testProcessViewFormatting() {
    ProcessSnapshot running;
    running.id = 3;
    running.name = "alpha";
    running.state = ProcessState::RUNNING;
    running.currentLine = 7;
    running.linesOfCode = 42;
    running.logs = {"(10/24/2026 02:06:38PM) Core:0 \"Hello world from alpha!\""};

    const std::vector<std::string> runningLines = ConsoleUI::formatProcessView(running);
    CHECK(containsLine(runningLines, "Process name: alpha"));
    CHECK(containsLine(runningLines, "Id: 3"));
    CHECK(containsLine(runningLines, "Logs:"));
    CHECK(containsLine(runningLines, "Hello world from alpha!"));
    CHECK(containsLine(runningLines, "Current instruction line: 7"));
    CHECK(containsLine(runningLines, "Lines of code: 42"));
    CHECK(!containsLine(runningLines, "Finished!"));

    ProcessSnapshot finished = running;
    finished.state = ProcessState::FINISHED;

    const std::vector<std::string> finishedLines = ConsoleUI::formatProcessView(finished);
    CHECK(containsLine(finishedLines, "Process name: alpha"));
    CHECK(containsLine(finishedLines, "Finished!"));
    CHECK(!containsLine(finishedLines, "Current instruction line"));
    CHECK(!containsLine(finishedLines, "Lines of code"));

    ProcessSnapshot empty;
    empty.name = "quiet";
    const std::vector<std::string> emptyLines = ConsoleUI::formatProcessView(empty);
    CHECK(containsLine(emptyLines, "(no output yet)"));
}

void testSystemListFormatting() {
    SystemSnapshot snapshot;
    snapshot.numCpu = 2;
    snapshot.coresUsed = 1;
    snapshot.coresAvailable = 1;
    snapshot.cpuUtilization = 50;

    ActiveProcessInfo active;
    active.id = 1;
    active.name = "alpha";
    active.state = ProcessState::RUNNING;
    active.core = 0;
    active.currentLine = 3;
    active.linesOfCode = 10;
    snapshot.active.push_back(active);

    FinishedProcessInfo done;
    done.id = 2;
    done.name = "beta";
    done.linesOfCode = 8;
    snapshot.finished.push_back(done);

    const std::vector<std::string> lines = ConsoleUI::formatSystemList(snapshot);
    CHECK(containsLine(lines, "CPU utilization: 50%"));
    CHECK(containsLine(lines, "Cores used: 1"));
    CHECK(containsLine(lines, "Cores available: 1"));
    CHECK(containsLine(lines, "Running processes:"));
    CHECK(containsLine(lines, "Finished processes:"));
    CHECK(containsLine(lines, "alpha"));
    CHECK(containsLine(lines, "Core: 0"));
    CHECK(containsLine(lines, "3 / 10"));
    CHECK(containsLine(lines, "beta"));
    CHECK(containsLine(lines, "8 / 8"));

    const std::vector<std::string> emptyLines =
        ConsoleUI::formatSystemList(SystemSnapshot{});
    CHECK(containsLine(emptyLines, "(none)"));
    CHECK_EQ(emptyLines.size(), static_cast<size_t>(9));
}

void testProcessSmiFormatting() {
    SystemSnapshot snapshot;
    snapshot.numCpu = 2;
    snapshot.coresUsed = 1;
    snapshot.cpuUtilization = 50;
    snapshot.memory.totalBytes = 1024;
    snapshot.memory.usedBytes = 128;

    ActiveProcessInfo active;
    active.id = 1;
    active.name = "alpha";
    active.memorySize = 256;
    snapshot.active.push_back(active);

    const std::vector<std::string> lines = ConsoleUI::formatProcessSmi(snapshot);
    CHECK(containsLine(lines, "PROCESS-SMI V01.00"));
    CHECK(containsLine(lines, "CPU-Util: 50%"));
    CHECK(containsLine(lines, "Memory Usage: 128B / 1024B"));
    CHECK(containsLine(lines, "Memory Util: 12%"));
    CHECK(containsLine(lines, "Running processes and memory usage:"));
    CHECK(containsLine(lines, "alpha"));
    CHECK(containsLine(lines, "256B"));
}

void testVmstatFormatting() {
    SystemSnapshot snapshot;
    snapshot.memory.totalBytes = 1024;
    snapshot.memory.usedBytes = 128;
    snapshot.memory.freeBytes = 896;
    snapshot.idleCpuTicks = 10;
    snapshot.activeCpuTicks = 30;
    snapshot.totalCpuTicks = 40;
    snapshot.memory.pagedIn = 5;
    snapshot.memory.pagedOut = 2;

    ActiveProcessInfo active;
    active.id = 1;
    active.name = "alpha";
    active.state = ProcessState::WAITING;
    active.pageCount = 4;
    active.memorySize = 256;
    snapshot.active.push_back(active);

    ProcessMemoryInfo memory;
    memory.pid = 1;
    memory.pageCount = 4;
    memory.residentPages = 2;
    memory.sizeBytes = 256;
    snapshot.memory.processes.push_back(memory);

    FinishedProcessInfo finished;
    finished.name = "fault";
    finished.termination = Termination::VIOLATION;
    finished.pageCount = 4;
    finished.memorySize = 256;
    snapshot.finished.push_back(finished);

    const std::vector<std::string> lines = ConsoleUI::formatVmstat(snapshot);
    CHECK(containsLine(lines, "Total memory: 1024 bytes"));
    CHECK(containsLine(lines, "Used memory: 128 bytes"));
    CHECK(containsLine(lines, "Free memory: 896 bytes"));
    CHECK(containsLine(lines, "Idle CPU ticks: 10"));
    CHECK(containsLine(lines, "Active CPU ticks: 30"));
    CHECK(containsLine(lines, "Total CPU ticks: 40"));
    CHECK(containsLine(lines, "Num paged in: 5"));
    CHECK(containsLine(lines, "Num paged out: 2"));
    CHECK(containsLine(lines, "alpha"));
    CHECK(containsLine(lines, "256B"));
    CHECK(containsLine(lines, "Waiting"));
    CHECK(containsLine(lines, "Finished processes: 1"));
    CHECK(containsLine(lines, "fault"));
    CHECK(containsLine(lines, "0B  Memory violation"));
}

} // namespace

int main() {
    testConfigParsing();
    testArithmeticAndPrint();
    testClamping();
    testPrintVariants();
    testPrintLiteralOperands();
    testForLoops();
    testTemplateRepeat();
    testLogCap();
    testProcessSleep();
    testGeneratedProgram();
    testUserProgramParser();
    testReadWriteMemory();
    testMemoryViolation();
    testReadViolation();
    testSymbolTableLimit();
    testMemoryManagerBasics();
    testPageReplacementAndBackingStore();
    testLruEviction();
    testNonStandardFrameSize();
    testSingleFrameCrossPage();
    testSchedulerWithoutPreemption("fcfs", 0);
    testSchedulerWithoutPreemption("fcfs", 1);
    testSchedulerWithoutPreemption("rr", 0);
    testSchedulerRoundRobin();
    testRoundRobinWithOneFrame();
    testTwoProcessesShareTwoFrames();
    testBatchGeneration();
    testBatchSkipsExistingNames();
    testBatchMemorySizes();
    testDemoMemorySizes();
    testDelay();
    testSchedulerSleep();
    testFinalSleep();
    testSchedulerMemoryCounters();
    testSchedulerPageFaults();
    testSnapshot();
    testProcessViewFormatting();
    testSystemListFormatting();
    testProcessSmiFormatting();
    testVmstatFormatting();

    std::cout << "Checks run: " << g_checks << ", failures: " << g_failures << '\n';
    if (g_failures != 0) {
        std::cout << "TESTS FAILED\n";
        return 1;
    }

    std::cout << "ALL TESTS PASSED\n";
    return 0;
}
