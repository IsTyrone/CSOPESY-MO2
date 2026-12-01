# CSOPESY MO2 — Process Scheduler with Demand Paging

A Windows command-line emulator for a multicore operating system. It supports first-come, first-served (FCFS) and round-robin (RR) scheduling, per-process virtual memory, and demand paging with least-recently-used (LRU) page replacement.

**Group members** · Carlo Barreo, Gaibril Kyle, David Javier, and Tyrone Lee

## Build and run

Use Windows and a C++17 compiler. The build scripts use MinGW-w64 `g++`. They check `PATH` first and then try `D:\School\C_CMD\bin\g++.exe`. Run these commands in PowerShell from the repository folder.

```powershell
.\build.bat
.\csopesy.exe
```

The build produces a statically linked `csopesy.exe`. To compile it manually, use this command from the same folder.

```powershell
g++ -std=c++17 -O2 -Wall -Wextra -static -static-libgcc -static-libstdc++ -o csopesy.exe main.cpp Util.cpp Config.cpp Instruction.cpp MemoryManager.cpp Process.cpp SchedulerCore.cpp Scheduler.cpp ConsoleUI.cpp CommandInterpreter.cpp
```

Launch the emulator from the folder containing [`config.txt`](config.txt). At the `root>` prompt, enter `initialize` to load the configuration and start the scheduler. `exit` is also available before initialization. A successful reinitialization clears the previous processes and resets the backing store.

## Command reference

| Command | Behavior |
| --- | --- |
| `initialize` | Validates `config.txt`, prints the effective settings, and starts the scheduler. |
| `screen -s <name> <memory>` | Creates and opens a process with a randomly generated program. |
| `screen -c <name> <memory> "<instructions>"` | Creates and opens a process with 1–50 semicolon-separated instructions. |
| `screen -r <name>` | Reopens a ready, running, or sleeping process. A missing or normally finished process returns `Process <name> not found.` A process terminated by a memory violation returns the violation details. |
| `screen -ls` | Shows CPU utilization, core counts, and active and finished processes. Ready and sleeping processes display `Core: -`. |
| `scheduler-start` | Starts generating processes named `p01`, `p02`, and so on. `scheduler-test` is an alias. |
| `scheduler-stop` | Stops generating new processes. Existing processes continue running. |
| `process-smi` | Shows CPU utilization, physical memory usage, and allocated virtual memory per active process. |
| `vmstat` | Shows total, used, and free physical memory in bytes, CPU tick totals, cumulative page-ins and page-outs, and process states with virtual and resident page counts. |
| `report-util` | Saves the `screen -ls` report to `csopesy-log.txt` and prints its absolute path. Each report overwrites the previous one. |
| `help` | Lists available commands. |
| `exit` | Stops the scheduler and exits the emulator from the root prompt. |

Both process creation commands require a unique name and a power-of-two memory size from 64 through 65,536 bytes. An invalid size prints `invalid memory allocation`. An invalid custom instruction or instruction count prints `invalid command`. Use `\"` for quotes inside a custom instruction string.

Inside a process screen, `process-smi` refreshes the logs and instruction progress without clearing prior output. After completion, it displays `Finished!`. Enter `exit` to return to the root prompt.

## Configuration

[`config.txt`](config.txt) contains one `<parameter> <value>` pair per line. Parameter names are case-insensitive. Blank lines and text after `#` are ignored. Unknown parameters produce a warning. Missing or invalid configuration prevents a new scheduler session from starting.

| Parameter | Allowed values | Default | Purpose |
| --- | --- | --- | --- |
| `num-cpu` | 1–128 | 4 | Number of simulated cores |
| `scheduler` | `fcfs` or `rr` | `rr` | Scheduling algorithm, optionally quoted |
| `quantum-cycles` | 0–2³² | 5 | Round-robin time slice in cycles. Zero disables preemption. FCFS ignores this setting. |
| `batch-process-freq` | 1–2³² | 1 | Cycles between generated processes |
| `min-ins` | 1–2³² | 1,000 | Minimum instructions per generated process |
| `max-ins` | 1–2³² | 2,000 | Maximum instructions per generated process |
| `delay-per-exec` | 0–2³² | 0 | Busy-wait cycles after an instruction |
| `max-overall-mem` | 64–65,536 bytes | 16,384 | Total physical memory |
| `mem-per-frame` | 64–65,536 bytes | 64 | Size of a physical frame and virtual page |
| `min-mem-per-proc` | 64–65,536 bytes | 64 | Minimum virtual memory for a batch process |
| `max-mem-per-proc` | 64–65,536 bytes | 256 | Maximum virtual memory for a batch process |

The four memory settings must be powers of two. The minimum in each pair must be at most its maximum, and `mem-per-frame` must be at most `max-overall-mem`. `delays-per-exec` is accepted as an alias for `delay-per-exec`.

## Instructions

| Instruction | Behavior |
| --- | --- |
| `PRINT message`, `PRINT "Value from: " var`, or `PRINT("Result: " + var)` | Logs text and, when supplied, a variable or numeric value. The expression form accepts decimal and hexadecimal literals. |
| `DECLARE var value` | Assigns a value to a variable. |
| `ADD dest left right` | Adds two variables or numeric operands and stores the result in `dest`. |
| `SUBTRACT dest left right` | Subtracts `right` from `left` and stores the result in `dest`. |
| `SLEEP cycles` | Releases the core while the process waits for the requested cycles. A final `SLEEP` completes when its timer expires. |
| `READ var 0xaddr` | Reads a 16-bit word from the address into `var`. |
| `WRITE 0xaddr value` | Writes a 16-bit word to the address. The value can be a variable or a number. |

Generated programs can also contain `FOR` loops. The `screen -c` parser accepts the instructions in the table.

Each process reserves its first 64 virtual bytes for up to 32 unsigned 16-bit variables. Reads of undeclared variables return zero. A new destination uses the next available slot, and destinations beyond the slot limit are ignored. Addition saturates at 65,535 and subtraction clamps at zero.

`READ` and `WRITE` use hexadecimal addresses starting with `0x` or `0X`. Words are little-endian, and both bytes must fit in the process's memory. Reading unwritten memory returns zero. An out-of-range access terminates the process. `screen -r <name>` then reports the error in this format.

```text
Process <name> shut down due to memory access violation error that occurred at HH:MM:SS. 0x<address> invalid.
```

## Scheduling and paging

- Physical frame count caps concurrent dispatch. With 16 cores and one frame, at most one process runs at a time. Two frames allow two processes to run even when both have multiple virtual pages. All configured cores count toward CPU utilization.
- **FCFS** lets a process keep its core until it finishes or sleeps. **RR** places a process at the back of the ready queue once a positive quantum expires, before the next dispatch. With `quantum-cycles 0`, a round-robin process keeps its core until it finishes or sleeps.
- A core executes at most one instruction per tick. An execution delay holds the core. `vmstat` counts instruction, busy-wait, stalled, and idle ticks separately.
- An access to a nonresident page triggers a page fault. The emulator uses a free frame or evicts the least recently used page. New pages are zero-filled.
- Dirty pages are written to `csopesy-backing-store.txt` on eviction or process termination. The emulator reloads saved pages directly from that file. Page records use the format `<pid> <page> <hex bytes>`.
- The emulator releases a process's frames at termination. It keeps up to 100 log lines per process and up to 1,000 finished processes for reporting.

## Tests and timing

```powershell
.\test.bat
```

The script builds and runs `tests.exe`. The suite covers configuration, instruction parsing and execution, FCFS and RR scheduling, memory violations, cross-page reads and writes, LRU eviction, backing-store reloads, and console report formatting. A successful run prints `ALL TESTS PASSED` and returns exit code `0`.

The default tick interval is 50 ms. Pass `--tick-ms 5` or `--tick-ms=5` to change it. The accepted range is 1–10,000 ms. The command-line option takes priority over `CSOPESY_TICK_MS`. Set `CSOPESY_SEED` to a nonzero integer to reproduce random program and allocation choices.

```powershell
$env:CSOPESY_SEED = '123'
.\csopesy.exe --tick-ms 5
```

### One-frame paging test

1. In a test copy of `config.txt`, set `max-overall-mem` and `mem-per-frame` to `64`. Launch the emulator from that folder and enter `initialize`.
2. At the root prompt, run the following command.

   ```text
   screen -c demo 256 "DECLARE x 15; WRITE 0x40 x; READ y 0x40; PRINT(\"Result: \" + y); SLEEP 70"
   ```

3. Enter `process-smi` in the process screen to see `Result: 15` after the instructions run. Enter `exit` to return to the root prompt.
4. Run `vmstat` to see page-ins and page-outs. Once the process finishes, its row shows zero resident pages. The backing-store record for page `1` begins with `0f00` in its byte field, the little-endian encoding of `15`.

## Source layout

| File | Role |
| --- | --- |
| [`main.cpp`](main.cpp) | Program entry point and startup options |
| [`CommandInterpreter.cpp`](CommandInterpreter.cpp), [`ConsoleUI.cpp`](ConsoleUI.cpp) | Command routing, process screens, and reports |
| [`Scheduler.cpp`](Scheduler.cpp), [`SchedulerCore.cpp`](SchedulerCore.cpp) | Background ticks, core dispatch, and batch generation |
| [`Process.cpp`](Process.cpp), [`Instruction.cpp`](Instruction.cpp) | Process state, instruction execution, parsing, and generation |
| [`MemoryManager.cpp`](MemoryManager.cpp) | Frames, page tables, page replacement, and backing store |
| [`Config.cpp`](Config.cpp), [`Util.cpp`](Util.cpp) | Configuration validation and shared utilities |
| [`tests.cpp`](tests.cpp) | Test suite |

The plain-text documentation is available in [`README.txt`](README.txt).
