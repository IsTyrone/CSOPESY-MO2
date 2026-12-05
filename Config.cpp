#include "Config.h"
#include "Util.h"

#include <fstream>
#include <sstream>

namespace {

constexpr uint64_t kMaxU32Inc = 4294967296ULL; // 2^32
constexpr uint64_t kMinOverallMem = 64;       // 2^6
constexpr uint64_t kMaxOverallMem = 65536;     // 2^16, per the MO2 spec
constexpr uint64_t kMinFrameSize = 8;

std::string stripQuotes(const std::string& value) {
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        return value.substr(1, value.size() - 2);
    }
    return value;
}

bool parseMemoryValue(const std::string& key, const std::string& value,
                      uint64_t minimum, uint64_t maximum,
                      uint64_t& out, std::vector<std::string>& errors) {
    uint64_t number = 0;
    if (!util::parseU64(value, number)) {
        errors.push_back(key + ": not a valid unsigned integer: " + value);
        return false;
    }
    if (number < minimum || number > maximum) {
        errors.push_back(key + ": must be in [" + std::to_string(minimum) +
                         ", " + std::to_string(maximum) + "] (got " + value + ")");
        return false;
    }
    out = number;
    return true;
}

bool parseField(const std::string& key, const std::string& value,
                Config& cfg, std::vector<std::string>& errors) {
    uint64_t number = 0;

    if (key == "num-cpu") {
        if (!util::parseU64(value, number)) {
            errors.push_back("num-cpu: not a valid unsigned integer: " + value);
            return true;
        }
        if (number < 1 || number > 128) {
            errors.push_back("num-cpu: must be in [1, 128] (got " + value + ")");
            return true;
        }
        cfg.numCpu = static_cast<int>(number);
        return true;
    }

    if (key == "scheduler") {
        const std::string sched = util::toLower(stripQuotes(value));
        if (sched != "fcfs" && sched != "rr") {
            errors.push_back("scheduler: must be \"fcfs\" or \"rr\" (got " + value + ")");
            return true;
        }
        cfg.scheduler = sched;
        return true;
    }

    struct U64Field {
        const char* name;
        uint64_t Config::*member;
        uint64_t minimum;
    };
    static const U64Field fields[] = {
        {"quantum-cycles",     &Config::quantumCycles,    0},
        {"batch-process-freq", &Config::batchProcessFreq, 1},
        {"min-ins",            &Config::minIns,           1},
        {"max-ins",            &Config::maxIns,           1},
        {"delay-per-exec",     &Config::delayPerExec,     0},
        {"delays-per-exec",    &Config::delayPerExec,     0},
    };

    for (const auto& field : fields) {
        if (key == field.name) {
            if (!util::parseU64(value, number)) {
                errors.push_back(std::string(field.name) +
                                 ": not a valid unsigned integer: " + value);
                return true;
            }
            if (number < field.minimum || number > kMaxU32Inc) {
                errors.push_back(std::string(field.name) + ": must be in [" +
                                 std::to_string(field.minimum) + ", 2^32] (got " +
                                 value + ")");
                return true;
            }
            cfg.*(field.member) = number;
            return true;
        }
    }

    if (key == "max-overall-mem") {
        uint64_t parsed = 0;
        if (parseMemoryValue(key, value, kMinOverallMem, kMaxOverallMem,
                             parsed, errors)) {
            if (!util::isPowerOfTwo(parsed)) {
                errors.push_back("max-overall-mem: must be a power of 2 (got " + value + ")");
            } else {
                cfg.maxOverallMem = parsed;
            }
        }
        return true;
    }

    if (key == "mem-per-frame") {
        uint64_t parsed = 0;
        if (parseMemoryValue(key, value, kMinFrameSize, kMaxOverallMem,
                             parsed, errors)) {
            if (!util::isPowerOfTwo(parsed)) {
                errors.push_back("mem-per-frame: must be a power of 2 (got " + value + ")");
            } else {
                cfg.memPerFrame = parsed;
            }
        }
        return true;
    }

    if (key == "min-mem-per-proc" || key == "max-mem-per-proc") {
        uint64_t parsed = 0;
        if (parseMemoryValue(key, value, Config::kMinProcessMem, Config::kMaxProcessMem,
                             parsed, errors)) {
            if (!util::isPowerOfTwo(parsed)) {
                errors.push_back(key + ": must be a power of 2 (got " + value + ")");
            } else if (key == "min-mem-per-proc") {
                cfg.minMemPerProc = parsed;
            } else {
                cfg.maxMemPerProc = parsed;
            }
        }
        return true;
    }

    return false; // unknown key
}

} // namespace

bool Config::isValidProcessMemorySize(uint64_t size) {
    return size >= kMinProcessMem && size <= kMaxProcessMem && util::isPowerOfTwo(size);
}

ConfigLoadResult Config::loadFromFile(const std::string& path) {
    std::ifstream file(path);
    if (!file.is_open()) {
        ConfigLoadResult result;
        result.errors.push_back("Could not open " + path +
                                " (run the program from the folder that contains config.txt).");
        return result;
    }
    return parse(file);
}

ConfigLoadResult Config::parse(std::istream& in) {
    Config cfg;
    ConfigLoadResult result;
    std::string raw;
    int lineNumber = 0;

    while (std::getline(in, raw)) {
        ++lineNumber;
        std::string line = util::trim(raw);

        const auto comment = line.find('#');
        if (comment != std::string::npos) line = util::trim(line.substr(0, comment));
        if (line.empty()) continue;

        const auto split = line.find_first_of(" \t");
        if (split == std::string::npos) {
            result.errors.push_back("line " + std::to_string(lineNumber) +
                                    ": expected '<parameter> <value>'");
            continue;
        }

        const std::string key = util::toLower(util::trim(line.substr(0, split)));
        const std::string value = util::trim(line.substr(split));

        if (key.empty() || value.empty()) {
            result.errors.push_back("line " + std::to_string(lineNumber) +
                                    ": expected '<parameter> <value>'");
            continue;
        }

        if (!parseField(key, value, cfg, result.errors)) {
            result.warnings.push_back("line " + std::to_string(lineNumber) +
                                      ": unknown parameter '" + key + "' (ignored)");
        }
    }

    if (cfg.minIns > cfg.maxIns) {
        result.errors.push_back("min-ins must be less than or equal to max-ins");
    }
    if (cfg.minMemPerProc > cfg.maxMemPerProc) {
        result.errors.push_back("min-mem-per-proc must be less than or equal to max-mem-per-proc");
    }
    if (cfg.memPerFrame > cfg.maxOverallMem) {
        result.errors.push_back("mem-per-frame must not exceed max-overall-mem");
    } else if (cfg.maxOverallMem % cfg.memPerFrame != 0) {
        result.warnings.push_back(
            "max-overall-mem is not a multiple of mem-per-frame; the remainder is unused");
    }

    result.config = cfg;
    result.ok = result.errors.empty();
    return result;
}

std::vector<std::string> Config::summary() const {
    return {
        "  num-cpu:            " + std::to_string(numCpu),
        "  scheduler:          " + scheduler,
        "  quantum-cycles:     " + std::to_string(quantumCycles),
        "  batch-process-freq: " + std::to_string(batchProcessFreq),
        "  min-ins:            " + std::to_string(minIns),
        "  max-ins:            " + std::to_string(maxIns),
        "  delay-per-exec:     " + std::to_string(delayPerExec),
        "  max-overall-mem:    " + std::to_string(maxOverallMem) + " bytes",
        "  mem-per-frame:      " + std::to_string(memPerFrame) + " bytes",
        "  min-mem-per-proc:   " + std::to_string(minMemPerProc) + " bytes",
        "  max-mem-per-proc:   " + std::to_string(maxMemPerProc) + " bytes",
    };
}
