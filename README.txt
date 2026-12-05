========================================================================
 CSOPESY MO2 - Process Scheduler with Demand Paging
========================================================================

Group members:
  Carlo Barreo
  Gaibril Kyle
  David Javier
  Tyrone Lee

Last updated: 10-24-2026

------------------------------------------------------------------------
1. OVERVIEW
------------------------------------------------------------------------
This program is the MO2 version of the CSOPESY process-scheduler
emulator. It keeps every MO1 feature and adds a simulated memory
manager:

  - every process owns a virtual address space whose size is chosen when
    the process is created;
  - physical memory is divided into fixed-size frames;
  - pages are copied into frames only when an instruction touches them
    (demand paging);
  - when no frame is free, the least-recently-used (LRU) page is evicted;
  - dirty evicted pages are written to csopesy-backing-store.txt and are
    restored if the page is referenced again.

The scheduler still runs on a background thread, one CPU cycle per tick,
and the console still has a root shell and a per-process "screen".

------------------------------------------------------------------------
2. FILES
------------------------------------------------------------------------
  main.cpp               Program entry point (argument and env parsing)
  CommandInterpreter.*   Command dispatch and screen/attach logic
  ConsoleUI.*            Banner, screen, process-smi, vmstat, reports
  Scheduler.*            Background scheduler thread (tick timer)
  SchedulerCore.*        Ready queue, cores, FCFS/RR, batch generation
  Process.*              Instruction execution, symbol table, logs, state
  Instruction.*          Instruction model, generator, screen -c parser
  MemoryManager.*        Frames, page tables, LRU, backing store
  Config.*               config.txt parser and validation
  Util.*                 Small helpers (trim, parsing, timestamps)
  tests.cpp              Deterministic unit/self tests
  build.bat              Builds csopesy.exe
  test.bat               Builds and runs tests.exe
  config.txt             Sample configuration file
  README.txt             This file

------------------------------------------------------------------------
3. REQUIREMENTS
------------------------------------------------------------------------
  C++17 compiler. This project was built and tested with MinGW-w64 g++.
  Windows (the console handling code uses the Win32 console API).

------------------------------------------------------------------------
4. BUILDING
------------------------------------------------------------------------
Option A - script (recommended):

  build.bat

This produces csopesy.exe in the project folder. The script looks for
g++ on PATH, then tries D:\School\C_CMD\bin\g++.exe. The executable is
built with static linking so it runs without MinGW runtime DLLs.

Option B - manual command:

  g++ -std=c++17 -O2 -Wall -Wextra -static -static-libgcc
      -static-libstdc++ -o csopesy.exe main.cpp Util.cpp Config.cpp
      Instruction.cpp MemoryManager.cpp Process.cpp SchedulerCore.cpp
      Scheduler.cpp ConsoleUI.cpp CommandInterpreter.cpp

------------------------------------------------------------------------
5. RUNNING
------------------------------------------------------------------------
  csopesy.exe

Run it from the folder that contains config.txt. At startup the banner is
printed and the prompt "root>" appears. The first command must be
"initialize"; every command except "exit" is rejected until then.

  initialize      Reads config.txt, prints the loaded settings, creates
                  the memory manager and backing store, and starts the
                  scheduler. Re-running it stops the current scheduler,
                  reloads config.txt, and clears all previous processes.
  exit            Terminates the program. The scheduler thread is stopped
                  and joined before the process exits.

If config.txt is missing or invalid, initialize prints every problem it
found and does not start the scheduler. Unknown parameters are ignored
with a warning.

------------------------------------------------------------------------
6. COMMANDS
------------------------------------------------------------------------
  initialize
      Load config.txt and start the scheduler. Required before anything
      else. Prints the effective configuration.

  screen -ls
      Shows the system state:
        CPU utilization: <used>/<total> as a percentage
        Cores used: <n>
        Cores available: <n>
        Running processes:
            <name> (<start time>)  Core: <n>  <current line> / <lines>
        Finished processes:
            <name> (<start time>)  Finished  <lines> / <lines>
      Processes that are ready or sleeping are listed with "Core: -".
      Process start times use the MM/DD/YYYY HH:MM:SSAM format.

  screen -s <process name> <process memory size>
      Creates a process with the given name and memory size, then
      attaches to it. The program is randomly generated with between
      min-ins and max-ins instructions. Names must be unique.

      The memory size must be a power of two in [8, 65536]. If it is
      not, the program prints exactly:

        invalid memory allocation

  screen -c <process name> <process memory size> "<instructions>"
      Creates a process from 1 to 50 semicolon-separated instructions and
      attaches to it. The memory-size rule is the same as screen -s; an
      invalid size prints exactly:

        invalid memory allocation

      Invalid instruction syntax, or an instruction count outside 1-50,
      prints exactly:

        invalid command

      Example:

        screen -c demo 256 "DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; WRITE 0x40 varA; READ varC 0x40; PRINT(\"Result: \" + varC)"

      Backslash-escaped quotes inside the instruction string are also
      accepted.

  screen -r <process name>
      Attaches to a process that is still active (ready, running, or
      sleeping). If the process already finished normally, or never
      existed, the program prints:

        Process <name> not found.

      If the process was terminated by a memory access violation, it
      prints the violation message described in section 8 instead.

  scheduler-start
      Starts generating dummy processes, one every batch-process-freq
      CPU cycles, named p01, p02, p03, ... ("scheduler-test" is accepted
      as an alias). Dummy process memory sizes are chosen from the powers
      of two between min-mem-per-proc and max-mem-per-proc.

  scheduler-stop
      Stops generating new dummy processes. Processes that already exist
      keep running.

  process-smi
      Shows the summarized memory view: CPU utilization, physical memory
      usage, memory utilization percentage, and each active process with
      its allocated memory size.

  vmstat
      Shows total/used/free memory in bytes, CPU tick counters, and the
      number of pages paged in and out. The process table shows page
      counts, resident pages, allocated memory, and state. Finished
      processes retain their original page count and show zero resident
      pages and allocated bytes because their memory has been released.

  report-util
      Writes the same report shown by "screen -ls" to csopesy-log.txt in
      the current working directory and prints the absolute path.

  help
      Prints the list of commands.

Inside a process screen:

  process-smi     Reprints the process view with the latest logs and
                  progress. It does NOT clear the screen, so previous
                  output stays visible. When the process has finished it
                  shows "Finished!" instead of the instruction counters.
  exit            Closes the screen and returns to the root prompt.

------------------------------------------------------------------------
7. CONFIGURATION (config.txt)
------------------------------------------------------------------------
One "<parameter> <value>" pair per line. Blank lines and everything after
'#' are ignored. The scheduler value may be quoted. Parameter names are
case-insensitive.

  Parameter            Range            Default  Meaning
  -------------------  ---------------  -------  ----------------------
  num-cpu              1 - 128          4        Number of CPU cores
  scheduler            fcfs | rr        rr       Scheduling algorithm
  quantum-cycles       0 - 2^32         5        RR time slice, in cycles.
                                                 Zero disables preemption.
  batch-process-freq   1 - 2^32         1        Cycles between dummy
                                                   process creations
  min-ins              1 - 2^32         1000     Minimum instructions
  max-ins              1 - 2^32         2000     Maximum instructions
  delay-per-exec       0 - 2^32         0        Cycles a process
                                                   busy-waits after each
                                                   instruction
  max-overall-mem      64 - 65536       16384    Physical memory, bytes;
                                                   power of two
  mem-per-frame         8 - 65536       64       Frame size, bytes;
                                                   power of two
  min-mem-per-proc      8 - 65536       64       Minimum dummy-process
                                                   memory, bytes; power
                                                   of two
  max-mem-per-proc      8 - 65536       256      Maximum dummy-process
                                                   memory, bytes; power
                                                   of two

"delays-per-exec" is accepted as a spelling variant of "delay-per-exec".
min-ins must be <= max-ins, min-mem-per-proc must be <= max-mem-per-proc,
and mem-per-frame must not exceed max-overall-mem. Each memory setting
must be a power of two within its listed range.

Sample config.txt:

  num-cpu 4
  scheduler "rr"
  quantum-cycles 5
  batch-process-freq 1
  min-ins 1000
  max-ins 2000
  delay-per-exec 0
  max-overall-mem 16384
  mem-per-frame 64
  min-mem-per-proc 64
  max-mem-per-proc 256

------------------------------------------------------------------------
8. PROCESS INSTRUCTIONS AND MEMORY
------------------------------------------------------------------------
Valid instructions:

  PRINT <message>              Prints a literal message.
  PRINT "Value from: " <var>   Prints a literal prefix and a variable.
  PRINT(<expr>)                PRINT("text" + var), PRINT("text" + 7), etc.
                               The value after '+' may be a variable, a
                               decimal literal, or a 0x-prefixed literal.
  DECLARE <var> <value>        Declares a variable and assigns a value.
  ADD <var> <var|number> <var|number>
                               Sums the operands into the first variable.
  SUBTRACT <var> <var|number> <var|number>
                               Subtracts, clamping at zero.
  SLEEP <cycles>               Moves the process to WAITING for N cycles
                               and frees its core.
  READ <var> <hex address>     Reads a 16-bit word into a variable.
  WRITE <hex address> <var|number>
                               Writes a 16-bit word to memory.

FOR is supported by the internal program generator, but it is not part
of the screen -c instruction set.

Memory rules:

  - Each process has a symbol table in the first 64 bytes of its own
    virtual address space: 32 variables x 2 bytes. Variables beyond the
    32nd slot are ignored.
  - Variable values are unsigned 16-bit (0 - 65535). Addition saturates
    at 65535; subtraction clamps at 0.
  - READ and WRITE use hexadecimal addresses with a 0x/0X prefix. The
    address must leave room for a complete 16-bit word, so the highest
    valid address is process_memory_size - 2.
  - Values are stored little-endian: the low byte is at the given
    address, the high byte at address + 1.
  - Reading memory that was never written returns 0.
  - An out-of-range READ or WRITE terminates the process. Accessing it
    with "screen -r <name>" prints exactly:

        Process <name> shut down due to memory access violation error that occurred at HH:MM:SS. 0x<address> invalid.

  - Using an undeclared variable reads 0. Writing to an undeclared
    destination creates a symbol-table entry if a slot is available.
  - Each process executes one instruction per CPU cycle (per tick).
  - A process SLEEPs for the given number of cycles, including when SLEEP
    is the final instruction. Its memory is released after it wakes and
    finishes. Sleep is tracked in scheduler cycles.
  - When delay-per-exec is greater than 0, the process occupies its core
    and busy-waits for that many cycles after each completed instruction
    without advancing its instruction pointer.
  - Each process keeps up to the last 100 log lines.
  - The system retains the most recent 1000 finished processes for
    screen -ls and report-util; older finished entries are pruned so a
    very long batch run cannot grow without bound.
  - When a process finishes, its simulated memory frames are released and
    it is moved to the finished list. Its logs, start time, finish time,
    and line count are kept for reporting.

Scheduling:

  - Physical frame count caps simultaneous dispatch. A process may
    use more than one virtual page. Pages remain eligible for eviction,
    and CPU utilization is measured against all configured cores.
  - FCFS: a process runs until it finishes or sleeps. No preemption.
  - RR: for a positive quantum, the scheduler moves a process to the
    back of the ready queue before the next dispatch once its quantum
    expires. A quantum of zero lets the process run until it finishes
    or sleeps. FCFS ignores this setting.
  - Sleeping processes are moved back to the ready queue when their
    sleep count reaches zero, so they rejoin at the back.
  - Dummy processes are generated at the start of every
    batch-process-freq-th cycle while the batch generator is running.
    Names that already exist are skipped (p01, p02, ... are incremented).

------------------------------------------------------------------------
9. MEMORY MODEL AND BACKING STORE
------------------------------------------------------------------------
Physical memory has floor(max-overall-mem / mem-per-frame) frames. Each
process has its own page table. A page is either resident in a frame or
absent.

  - The first access to an absent page is a page fault. A free frame is
    used if one exists; otherwise the LRU resident page is evicted.
  - A dirty evicted page is written to csopesy-backing-store.txt.
  - When a process finishes or is terminated, any dirty page still resident
    is written back before its frames are released.
  - A page that is paged back in is restored from the backing store. If
    it was never written, it is zero-filled.
  - Page-in and page-out counters are cumulative and are shown by vmstat.

The backing store file is created/truncated by "initialize" in the
current working directory. Each evicted page appends a line:

  <pid> <page> <hex bytes>

and a finished process appends:

  # pid <pid> finished

Each page table entry tracks the location of its latest saved page in
the text file. A page-in reads the saved bytes at that offset. The file
is flushed at the end of each scheduler tick and when the emulator exits.

------------------------------------------------------------------------
10. OUTPUT NOTES
------------------------------------------------------------------------
All memory values in process-smi and vmstat are printed in bytes. (The
spec mock shows MiB because it pictures a machine with gigabytes of RAM;
the simulated memory here is at most 65536 bytes, so bytes is the only
unit that stays readable.)

  process-smi prints the process-smi style box: a rule under the title,
  CPU-Util, Memory Usage, Memory Util, then a rule, "Running processes
  and memory usage:", another rule, and one line per active process.
  "Memory Usage" is the physical memory currently occupied by resident
  frames, out of max-overall-mem. "Memory Util" is that ratio as a
  percentage. Per-process values are the process's allocated virtual
  memory size.

  vmstat "Total memory" is max-overall-mem, "Used memory" is the bytes
  occupied by resident frames, and "Free memory" is the difference.
  All counters are cumulative for the current initialized session.
  Active CPU ticks count instruction execution. Busy-wait and stalled
  ticks count time spent on assigned cores without executing an
  instruction. Idle ticks count cores without work. The total is the
  sum of these four counters.

------------------------------------------------------------------------
11. TIMING OVERRIDES AND REPRODUCIBILITY
------------------------------------------------------------------------
The scheduler advances one cycle every 50 ms by default. For faster
demos or automated testing:

  csopesy.exe --tick-ms 5
  csopesy.exe --tick-ms=5

or set an environment variable before starting:

  set CSOPESY_TICK_MS=5      (cmd)
  $env:CSOPESY_TICK_MS=5     (PowerShell)

Accepted range is 1 - 10000 ms. The command line takes priority over the
environment variable.

Generated programs, dummy process names, and dummy process memory sizes
come from a random number generator. Set CSOPESY_SEED to a non-zero value
to make a run reproducible:

  set CSOPESY_SEED=123

These options are conveniences for testing only; the program behaves
normally when neither is provided.

------------------------------------------------------------------------
12. TESTING
------------------------------------------------------------------------
  test.bat

Builds tests.exe from tests.cpp and every emulator module, including the
threaded scheduler, the command interpreter, and the console formatters,
then runs it.

The suite covers config parsing and validation, arithmetic and clamping,
PRINT variants (including literal operands), log capping, SLEEP, FOR
nesting, instruction-template repetition, program generation bounds, the
screen -c parser, FCFS and RR scheduling, batch generation and naming,
scheduler-stop, delay-per-exec, snapshots, process-smi/vmstat formatting,
memory allocation, LRU page replacement, backing-store writeback,
cross-page word access with a single physical frame and with 128-byte
frames, READ and WRITE memory access violations, and the 32-variable
symbol-table limit.

The suite prints a single "Checks run: N, failures: 0" line and
"ALL TESTS PASSED" on success. The exit code is 0 on success and 1 on
failure.

------------------------------------------------------------------------
13. NOTES AND ASSUMPTIONS
------------------------------------------------------------------------
  - MO1 behavior is preserved. The only intentional command change is
    that "screen -s" now requires a memory size.
  - "screen -r" follows MO1: a normally finished process is reported as
    not found. A process terminated by a memory violation is reported
    with its violation message.
  - The banner, prompts, process screen layout, and report content follow
    the MO1 specification; process-smi and vmstat follow the MO2
    specification.
  - process-smi intentionally does not clear the screen, so logs stay
    visible between refreshes. Attaching to a new process does clear the
    screen.
  - The system report is always written to csopesy-log.txt in the working
    directory and is overwritten on each call.
  - Only "exit" terminates the program. "exit" inside a screen only
    closes that screen.
  - Re-running "initialize" clears all processes and truncates the
    backing store.
  - The scheduler runs on a background thread; the shell stays
    responsive while processes execute.

------------------------------------------------------------------------
14. ONE-FRAME PAGING TEST
------------------------------------------------------------------------
  To reproduce the one-frame test, set both max-overall-mem and
  mem-per-frame to 64 in a test copy of config.txt. Run csopesy.exe
  from that folder, enter initialize, and run:

    screen -c demo 256 "DECLARE x 15; WRITE 0x40 x; READ y 0x40; PRINT(\"Result: \" + y); SLEEP 70"

  Run process-smi in the process screen to see Result: 15. Type exit
  to return to the main menu, then run vmstat to see page-in and page-out
  counts. A later vmstat shows the process finished with zero resident
  pages. The backing store contains a record for page 1 starting with
  0f00, the little-endian representation of 15.
========================================================================
