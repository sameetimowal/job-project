#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <queue>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

struct TaskDefinition {
  std::string id;
  std::string name;
  int priority = 1;
  std::vector<std::string> depends_on;
  int duration_ms = 0;
  double fail_probability = 0.0;
};

struct CriticalPathInfo {
  std::int64_t length_ms = 0;
  std::vector<std::string> path;
};

struct TaskReport {
  std::string id;
  std::string name;
  int priority = 1;
  int attempts = 0;
  std::string status;
  std::optional<std::string> start_time;
  std::optional<std::string> end_time;
};

struct ExecutionReport {
  bool all_succeeded = false;
  std::int64_t wall_clock_ms = 0;
  CriticalPathInfo critical_path;
  std::vector<TaskReport> tasks;
};

struct SchedulerOptions {
  int workers = 4;
  int max_retries = 0;
  std::optional<std::uint32_t> seed;
};

class TaskScheduler {
 public:
  enum class RuntimeStatus {
    kPending,
    kQueued,
    kRunning,
    kCompleted,
    kFailed,
    kCanceled,
  };

  explicit TaskScheduler(std::vector<TaskDefinition> tasks);

  void Validate() const;
  CriticalPathInfo ComputeCriticalPath() const;
  std::vector<std::string> TopologicalOrder() const;
  void WriteDotFile(const std::string& path) const;
  ExecutionReport Execute(const SchedulerOptions& options);

 private:
  struct RuntimeTask {
    TaskDefinition definition;
    std::vector<int> dependents;
    int remaining_dependencies = 0;
    int attempts = 0;
    RuntimeStatus status = RuntimeStatus::kPending;
    std::optional<std::chrono::system_clock::time_point> first_start;
    std::optional<std::chrono::system_clock::time_point> terminal_end;
  };

  struct ReadyTask {
    int task_index = -1;
    int priority = 0;
    std::size_t enqueue_order = 0;
  };

  struct ReadyTaskCompare {
    bool operator()(const ReadyTask& left, const ReadyTask& right) const;
  };

  std::vector<TaskDefinition> tasks_;
  std::unordered_map<std::string, int> index_by_id_;
};

std::vector<TaskDefinition> LoadTasksFromJson(const std::string& path);
std::string FormatSystemTime(std::chrono::system_clock::time_point time_point);
