#include "task_scheduler.h"

#include <cstdint>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

struct CliOptions {
  std::string input_path;
  int workers = 4;
  int retries = 0;
  std::optional<std::string> dot_path;
  std::optional<std::uint32_t> seed;
};

void PrintUsage(const char* program_name) {
  std::cout << "Usage: " << program_name << " --input <tasks.json> [--workers N] [--retries N] [--dot graph.dot]"
            << " [--seed N]\n";
}

int ParsePositiveInt(const std::string& value, const std::string& flag_name, bool allow_zero) {
  std::size_t parsed_length = 0;
  int parsed_value = 0;
  try {
    parsed_value = std::stoi(value, &parsed_length);
  } catch (const std::exception&) {
    throw std::runtime_error("invalid value for " + flag_name + ": " + value);
  }

  if (parsed_length != value.size()) {
    throw std::runtime_error("invalid value for " + flag_name + ": " + value);
  }
  if (allow_zero ? parsed_value < 0 : parsed_value <= 0) {
    throw std::runtime_error(flag_name + " must be " + (allow_zero ? ">= 0" : ">= 1"));
  }
  return parsed_value;
}

CliOptions ParseArgs(int argc, char** argv) {
  CliOptions options;

  for (int index = 1; index < argc; ++index) {
    const std::string flag = argv[index];
    auto require_value = [&](const std::string& flag_name) -> std::string {
      if (index + 1 >= argc) {
        throw std::runtime_error("missing value for " + flag_name);
      }
      return argv[++index];
    };

    if (flag == "--input") {
      options.input_path = require_value(flag);
    } else if (flag == "--workers") {
      options.workers = ParsePositiveInt(require_value(flag), flag, false);
    } else if (flag == "--retries") {
      options.retries = ParsePositiveInt(require_value(flag), flag, true);
    } else if (flag == "--dot") {
      options.dot_path = require_value(flag);
    } else if (flag == "--seed") {
      options.seed = static_cast<std::uint32_t>(ParsePositiveInt(require_value(flag), flag, true));
    } else if (flag == "--help" || flag == "-h") {
      PrintUsage(argv[0]);
      std::exit(0);
    } else {
      throw std::runtime_error("unknown flag: " + flag);
    }
  }

  if (options.input_path.empty()) {
    throw std::runtime_error("--input is required");
  }

  return options;
}

void PrintReport(const ExecutionReport& report) {
  std::cout << "\nFinal Report\n";
  std::cout << "============\n";
  std::cout << "Total wall-clock time: " << report.wall_clock_ms << " ms\n";
  std::cout << "Critical path length: " << report.critical_path.length_ms << " ms\n";
  std::cout << "Theoretical minimum completion time: " << report.critical_path.length_ms << " ms\n";
  std::cout << "Critical path: ";
  for (std::size_t index = 0; index < report.critical_path.path.size(); ++index) {
    if (index > 0) {
      std::cout << " -> ";
    }
    std::cout << report.critical_path.path[index];
  }
  std::cout << "\nOverall result: " << (report.all_succeeded ? "success" : "completed_with_failures") << "\n\n";

  std::cout << "Per-task timings\n";
  std::cout << "----------------\n";
  for (const TaskReport& task : report.tasks) {
    std::cout << task.id << " [" << task.status << "] priority=" << task.priority << " attempts=" << task.attempts
              << '\n';
    std::cout << "  name: " << task.name << '\n';
    std::cout << "  start: " << (task.start_time.has_value() ? *task.start_time : "n/a") << '\n';
    std::cout << "  end: " << (task.end_time.has_value() ? *task.end_time : "n/a") << "\n\n";
  }
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const CliOptions cli = ParseArgs(argc, argv);
    TaskScheduler scheduler(LoadTasksFromJson(cli.input_path));
    scheduler.Validate();

    if (cli.dot_path.has_value()) {
      scheduler.WriteDotFile(*cli.dot_path);
      std::cout << "Wrote dependency graph to " << *cli.dot_path << '\n';
    }

    SchedulerOptions options;
    options.workers = cli.workers;
    options.max_retries = cli.retries;
    options.seed = cli.seed;

    const ExecutionReport report = scheduler.Execute(options);
    PrintReport(report);
    return report.all_succeeded ? 0 : 2;
  } catch (const std::exception& error) {
    std::cerr << "Error: " << error.what() << '\n';
    return 1;
  }
}
