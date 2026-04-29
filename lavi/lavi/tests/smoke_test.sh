#!/bin/sh

set -eu

make >/dev/null

./bin/task_scheduler --input examples/tasks.json --workers 4 >/dev/null
./bin/task_scheduler --input examples/retry_tasks.json --workers 2 --retries 2 --seed 7 >/dev/null

if ./bin/task_scheduler --input examples/cycle_tasks.json >/dev/null 2>&1; then
  echo "expected cycle detection to fail"
  exit 1
fi

if ./bin/task_scheduler --input examples/cancel_tasks.json --workers 2 --retries 1 >/dev/null 2>&1; then
  echo "expected downstream cancellation run to return failure"
  exit 1
fi

echo "smoke tests passed"
