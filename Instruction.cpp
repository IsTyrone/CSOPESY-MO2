#include "Instruction.h"
#include "Util.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace {

constexpr uint64_t kTemplateLimit = 128;
constexpr size_t kMaxUserInstructions = 50;

std::string pickVar(std::mt19937_64& rng) {
    static const std::array<const char*, 3> names = {"x", "y", "z"};
    std::uniform_int_distribution<int> pick(0, static_cast<int>(names.size()) - 1);
    return names[pick(rng)];
}

std::string pickOperand(std::mt19937_64& rng) {
    std::uniform_int_distribution<int> pick(0, 1);
    if (pick(rng) == 0) return pickVar(rng);

    std::uniform_int_distribution<int> value(0, 100);
    return std::to_string(value(rng));
}

Instruction makeDeclare(std::mt19937_64& rng, const std::string& var) {
    Instruction ins;
    ins.op = Op::DECLARE;
    ins.a = var;
    std::uniform_int_distribution<int> value(0, 100);
    ins.b = std::to_string(value(rng));
    return ins;
}

Instruction makePrintDefault() {
    Instruction ins;
    ins.op = Op::PRINT;
    return ins;
}

Instruction makeSleep(std::mt19937_64& rng) {
    Instruction ins;
    ins.op = Op::SLEEP;
    std::uniform_int_distribution<int> ticks(1, 3);
    ins.a = std::to_string(ticks(rng));
    return ins;
}

Instruction makeArithmetic(std::mt19937_64& rng, bool add) {
    Instruction ins;
    ins.op = add ? Op::ADD : Op::SUBTRACT;
    ins.a = pickVar(rng);
    ins.b = pickOperand(rng);
    ins.c = pickOperand(rng);
    return ins;
}

std::string randomAddress(std::mt19937_64& rng, uint64_t memorySize) {
    // The first 64 bytes hold the 32-slot symbol table, so generated data
    // accesses start after it whenever the process has room.
    constexpr uint64_t kSymbolTableBytes = 64;
    if (memorySize < kSymbolTableBytes + 2) return "0x0";

    const uint64_t maxAddress = memorySize - 2;
    const uint64_t slots = (maxAddress - kSymbolTableBytes) / 2 + 1;
    const uint64_t address = kSymbolTableBytes + (rng() % slots) * 2;
    return util::toHex(address);
}

Instruction makeRead(std::mt19937_64& rng, uint64_t memorySize) {
    Instruction ins;
    ins.op = Op::READ;
    ins.a = pickVar(rng);
    ins.b = randomAddress(rng, memorySize);
    return ins;
}

Instruction makeWrite(std::mt19937_64& rng, uint64_t memorySize) {
    Instruction ins;
    ins.op = Op::WRITE;
    ins.a = randomAddress(rng, memorySize);
    ins.b = pickOperand(rng);
    return ins;
}

std::vector<std::string> splitInstructions(const std::string& text) {
    std::vector<std::string> parts;
    std::string current;
    bool inQuotes = false;

    for (char c : text) {
        if (c == '"') inQuotes = !inQuotes;
        if (c == ';' && !inQuotes) {
            const std::string trimmed = util::trim(current);
            if (!trimmed.empty()) parts.push_back(trimmed);
            current.clear();
        } else {
            current += c;
        }
    }

    const std::string trimmed = util::trim(current);
    if (!trimmed.empty()) parts.push_back(trimmed);
    return parts;
}

std::vector<std::string> splitWhitespace(const std::string& text) {
    std::vector<std::string> tokens;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i >= text.size()) break;
        size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        tokens.push_back(text.substr(start, i - start));
    }
    return tokens;
}

bool unquote(const std::string& text, std::string& out) {
    const std::string value = util::trim(text);
    if (value.size() >= 2) {
        const char first = value.front();
        const char last = value.back();
        if ((first == '"' && last == '"') || (first == '\'' && last == '\'')) {
            out = value.substr(1, value.size() - 2);
            return true;
        }
    }
    return false;
}

size_t findPlusOutsideQuotes(const std::string& text) {
    bool inQuotes = false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '"') inQuotes = !inQuotes;
        if (text[i] == '+' && !inQuotes) return i;
    }
    return std::string::npos;
}

bool isHexAddress(const std::string& text, uint64_t& out) {
    const std::string value = util::trim(text);
    if (value.size() < 3) return false;
    if (value[0] != '0' || (value[1] != 'x' && value[1] != 'X')) return false;
    return util::parseHexU64(value, out);
}

bool isOperand(const std::string& text) {
    if (util::isIdentifier(text) || util::isDecimalLiteral(text)) return true;
    uint64_t value = 0;
    return isHexAddress(text, value);
}

bool parsePrint(const std::string& raw, Instruction& ins) {
    const std::string rest = util::trim(raw);
    if (rest.empty()) {
        return true; // PRINT with no operands prints the default greeting.
    }

    if (rest.front() == '(') {
        if (rest.back() != ')') return false;
        const std::string inner = util::trim(rest.substr(1, rest.size() - 2));
        if (inner.empty()) return true;

        const size_t plus = findPlusOutsideQuotes(inner);
        if (plus != std::string::npos) {
            const std::string left = util::trim(inner.substr(0, plus));
            const std::string right = util::trim(inner.substr(plus + 1));
            std::string literal;
            if (!unquote(left, literal)) return false;
            if (!isOperand(right)) return false;
            ins.a = literal;
            ins.b = right;
            return true;
        }

        std::string literal;
        if (unquote(inner, literal)) {
            ins.a = literal;
            return true;
        }
        if (util::isIdentifier(inner)) {
            ins.b = inner;
            return true;
        }
        if (util::isDecimalLiteral(inner)) {
            ins.a = inner;
            return true;
        }
        return false;
    }

    if (rest.front() == '"' || rest.front() == '\'') {
        const char quote = rest.front();
        const size_t end = rest.find(quote, 1);
        if (end == std::string::npos) return false;

        ins.a = rest.substr(1, end - 1);
        const std::string remainder = util::trim(rest.substr(end + 1));
        if (remainder.empty()) return true;
        if (!util::isIdentifier(remainder)) return false;
        ins.b = remainder;
        return true;
    }

    if (util::isIdentifier(rest)) {
        ins.b = rest;
        return true;
    }

    ins.a = rest;
    return true;
}

bool parseInstruction(const std::string& segment, Instruction& ins) {
    const std::string text = util::trim(segment);
    if (text.empty()) return false;

    const size_t cut = text.find_first_of(" \t(");
    const std::string opcode = util::toLower(
        cut == std::string::npos ? text : text.substr(0, cut));
    const std::string rest = cut == std::string::npos
                                 ? std::string()
                                 : util::trim(text.substr(cut));

    if (opcode == "print") {
        ins.op = Op::PRINT;
        return parsePrint(rest, ins);
    }

    const std::vector<std::string> tokens = splitWhitespace(rest);

    if (opcode == "declare") {
        if (tokens.size() != 2) return false;
        if (!util::isIdentifier(tokens[0]) || !isOperand(tokens[1])) return false;
        ins.op = Op::DECLARE;
        ins.a = tokens[0];
        ins.b = tokens[1];
        return true;
    }

    if (opcode == "add" || opcode == "subtract") {
        if (tokens.size() != 3) return false;
        if (!util::isIdentifier(tokens[0]) ||
            !isOperand(tokens[1]) || !isOperand(tokens[2])) return false;
        ins.op = (opcode == "add") ? Op::ADD : Op::SUBTRACT;
        ins.a = tokens[0];
        ins.b = tokens[1];
        ins.c = tokens[2];
        return true;
    }

    if (opcode == "sleep") {
        if (tokens.size() != 1 || !util::isDecimalLiteral(tokens[0])) return false;
        ins.op = Op::SLEEP;
        ins.a = tokens[0];
        return true;
    }

    if (opcode == "read") {
        if (tokens.size() != 2) return false;
        uint64_t address = 0;
        if (!util::isIdentifier(tokens[0]) || !isHexAddress(tokens[1], address)) return false;
        ins.op = Op::READ;
        ins.a = tokens[0];
        ins.b = tokens[1];
        return true;
    }

    if (opcode == "write") {
        if (tokens.size() != 2) return false;
        uint64_t address = 0;
        if (!isHexAddress(tokens[0], address) || !isOperand(tokens[1])) return false;
        ins.op = Op::WRITE;
        ins.a = tokens[0];
        ins.b = tokens[1];
        return true;
    }

    // FOR is supported by the internal generator, not by screen -c.
    return false;
}

} // namespace

Program generateProgram(uint64_t minIns, uint64_t maxIns, uint64_t memorySize,
                        std::mt19937_64& rng) {
    if (minIns == 0) minIns = 1;
    if (maxIns < minIns) maxIns = minIns;

    std::uniform_int_distribution<uint64_t> count(minIns, maxIns);
    const uint64_t totalLines = count(rng);

    const uint64_t templateLen = std::min<uint64_t>(totalLines, kTemplateLimit);

    Program program;
    program.totalLines = totalLines;
    program.code.reserve(static_cast<size_t>(templateLen));

    if (templateLen == 1) {
        program.code.push_back(makePrintDefault());
        return program;
    }

    for (uint64_t i = 0; i < templateLen; ++i) {
        if (i == 0) {
            program.code.push_back(makeDeclare(rng, "x"));
        } else if (i == 1) {
            program.code.push_back(makeDeclare(rng, "y"));
        } else if (i == 2 && templateLen > 2) {
            program.code.push_back(makeDeclare(rng, "z"));
        } else if (i % 23 == 7) {
            program.code.push_back(makePrintDefault());
        } else if (i % 31 == 13) {
            program.code.push_back(makeSleep(rng));
        } else if (i % 3 == 0) {
            // Roughly a third of generated instructions touch the data area,
            // so memory pressure produces visible paging activity.
            program.code.push_back(makeWrite(rng, memorySize));
        } else if (i % 3 == 1) {
            program.code.push_back(makeRead(rng, memorySize));
        } else if (i % 11 == 2) {
            program.code.push_back(makeDeclare(rng, pickVar(rng)));
        } else if (i % 2 == 0) {
            program.code.push_back(makeArithmetic(rng, true));
        } else {
            program.code.push_back(makeArithmetic(rng, false));
        }
    }

    const bool hasPrint = std::any_of(
        program.code.begin(), program.code.end(),
        [](const Instruction& ins) { return ins.op == Op::PRINT; });
    if (!hasPrint) {
        program.code.back() = makePrintDefault();
    }

    return program;
}

Program parseUserProgram(const std::string& text, uint64_t memorySize,
                         std::string& error) {
    (void)memorySize;
    error.clear();

    const std::vector<std::string> segments = splitInstructions(text);
    if (segments.empty() || segments.size() > kMaxUserInstructions) {
        error = "invalid command";
        return Program{};
    }

    Program program;
    program.code.reserve(segments.size());

    for (const std::string& segment : segments) {
        Instruction ins;
        if (!parseInstruction(segment, ins)) {
            error = "invalid command";
            return Program{};
        }
        program.code.push_back(std::move(ins));
    }

    program.totalLines = static_cast<uint64_t>(program.code.size());
    return program;
}
