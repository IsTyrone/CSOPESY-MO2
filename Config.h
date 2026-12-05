#pragma once

#include <cstdint>
#include <istream>
#include <string>
#include <vector>

struct ConfigLoadResult;

struct Config {
    static constexpr uint64_t kMinProcessMem = 8;
    static constexpr uint64_t kMaxProcessMem = 65536;

    int      numCpu           = 4;
    std::string scheduler     = "rr";
    uint64_t quantumCycles    = 5;
    uint64_t batchProcessFreq = 1;
    uint64_t minIns           = 1000;
    uint64_t maxIns           = 2000;
    uint64_t delayPerExec     = 0;

    // MO2 memory parameters (bytes).
    uint64_t maxOverallMem    = 16384;
    uint64_t memPerFrame      = 64;
    uint64_t minMemPerProc    = 64;
    uint64_t maxMemPerProc    = 256;

    static ConfigLoadResult loadFromFile(const std::string& path);
    static ConfigLoadResult parse(std::istream& in);
    static bool isValidProcessMemorySize(uint64_t size);

    std::vector<std::string> summary() const;
};

struct ConfigLoadResult {
    bool ok = false;
    Config config;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
};
