#pragma once

#include <cstdint>
#include <random>
#include <string>
#include <vector>

enum class Op {
    PRINT,
    DECLARE,
    ADD,
    SUBTRACT,
    SLEEP,
    FOR,
    READ,
    WRITE
};

struct Instruction {
    Op op = Op::PRINT;

    // Operand meanings depend on the opcode:
    //   PRINT:    a = literal prefix (may be empty), b = optional variable name
    //   DECLARE:  a = destination variable, b = value/operand
    //   ADD/SUB:  a = destination variable, b = left operand, c = right operand
    //   SLEEP:    a = tick count operand
    //   FOR:      repeats = number of body executions, body = nested instructions
    //   READ:     a = destination variable, b = hexadecimal memory address
    //   WRITE:    a = hexadecimal memory address, b = value/operand
    std::string a;
    std::string b;
    std::string c;

    uint64_t repeats = 1;
    std::vector<Instruction> body;
};

struct Program {
    std::vector<Instruction> code;
    uint64_t totalLines = 0;
};

// Builds a compact instruction template that is repeated until totalLines is
// reached. READ/WRITE addresses are generated inside [0, memorySize - 2].
Program generateProgram(uint64_t minIns, uint64_t maxIns, uint64_t memorySize,
                        std::mt19937_64& rng);

// Parses the semicolon-separated instruction string accepted by "screen -c".
// Returns an empty program and sets error to "invalid command" on failure.
Program parseUserProgram(const std::string& text, uint64_t memorySize,
                         std::string& error);
