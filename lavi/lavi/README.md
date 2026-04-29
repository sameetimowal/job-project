# Concurrent Task Execution Engine

A dependency-aware, priority-aware task scheduler written in C++20. It models a simplified build system or job orchestrator: tasks are loaded from JSON, validated as a DAG, and executed on a bounded worker pool while respecting dependencies, priorities, retries, and downstream cancellation.

## Features

- Parses task definitions from JSON.
- Detects circular dependencies before execution using Kahn's algorithm.
- Schedules only dependency-ready tasks.
- Uses priority-based dispatch among ready tasks (`1` is highest priority).
- Runs tasks concurrently on a configurable worker pool.
- Prints real-time task start, retry, completion, and cancellation events with timestamps.
- Produces a final report with total wall-clock time, per-task timings, critical path, and theoretical minimum completion time.
- Exports a Graphviz DOT file for the dependency graph.
- Supports simulated failures with `fail_probability`, retries, and downstream cancellation.

## Project Layout

```text
.
├── Makefile
├── README.md
├── examples/
│   ├── cancel_tasks.json
│   ├── cycle_tasks.json
│   ├── retry_tasks.json
│   └── tasks.json
├── tests/
│   └── smoke_test.sh
└── src/
    ├── json.cpp
    ├── json.h
    ├── main.cpp
    ├── task_scheduler.cpp
    └── task_scheduler.h
```

## Build

This repo is dependency-free and uses the system C++ toolchain.

```bash
make
```

If your compiler is `g++` instead of `clang++`, update `CXX` in the `Makefile`.

## Run

```bash
./bin/task_scheduler --input examples/tasks.json --workers 4 --dot task_graph.dot
```

Retry example:

```bash
./bin/task_scheduler --input examples/retry_tasks.json --workers 2 --retries 2 --seed 7
```

Downstream cancellation example:

```bash
./bin/task_scheduler --input examples/cancel_tasks.json --workers 2 --retries 1
```

Cycle detection example:

```bash
./bin/task_scheduler --input examples/cycle_tasks.json
```

Run the smoke test suite:

```bash
make test
```

## Command-Line Flags

- `--input <file>`: required JSON task file.
- `--workers <N>`: maximum concurrent worker threads. Default: `4`.
- `--retries <N>`: retry failed tasks up to `N` times. Default: `0`.
- `--dot <file>`: optional Graphviz DOT output path.
- `--seed <N>`: optional deterministic RNG seed for failure simulation.

## Input Format

The root JSON can be either an array of tasks or an object with a `tasks` array.

```json
{
  "tasks": [
    {
      "id": "compile-core",
      "name": "Compile core library",
      "priority": 1,
      "depends_on": ["bootstrap"],
      "duration_ms": 900,
      "fail_probability": 0.15
    }
  ]
}
```

Required fields:

- `id`: unique task ID.
- `name`: display name for logs and reporting.
- `priority`: integer priority where `1` is highest.
- `depends_on`: list of task IDs that must finish successfully first.
- `duration_ms`: simulated execution duration.

Optional fields:

- `fail_probability`: value from `0.0` to `1.0` used to simulate task failure.

## Scheduling Approach

1. Parse and validate the JSON input.
2. Build the dependency graph and run Kahn's algorithm to detect cycles.
3. Compute the critical path as the longest weighted path in the DAG.
4. Seed a priority queue with zero-indegree tasks.
5. Worker threads pull from the ready queue, execute with `sleep_for`, and report results.
6. Completed tasks release dependents; terminal failures cancel the full downstream subgraph.

## VS Code

This repo includes:

- `.vscode/tasks.json` for build integration.
- `.vscode/launch.json` for launching the scheduler with the sample workload.

Open the folder in VS Code and use the default build task or the "Run task scheduler" launch configuration.

## Notes

- Priority only breaks ties among tasks that are already dependency-ready.
- The critical path length is the theoretical lower bound on total completion time for the DAG.
- The executable returns exit code `0` on full success, `2` when execution finishes with failures or cancellations, and `1` on validation or input errors.
