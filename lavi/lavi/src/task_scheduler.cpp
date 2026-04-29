#include "task_scheduler.h"

#include "json.h"

#include <algorithm>
#include <condition_variable>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <numeric>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

int RequireInt(const json::Value& value, const std::string& field_name) {
  if (!value.isNumber()) {
    throw std::runtime_error("field '" + field_name + "' must be a number");
  }
  return static_cast<int>(value.asNumber());
}

double OptionalDouble(const json::Value::Object& object, const std::string& field_name, double fallback) {
  auto it = object.find(field_name);
  if (it == object.end()) {
    return fallback;
  }
  if (!it->second.isNumber()) {
    throw std::runtime_error("field '" + field_name + "' must be a number");
  }
  return it->second.asNumber();
}

std::string StatusToString(TaskScheduler::RuntimeStatus status) {
  switch (status) {
    case TaskScheduler::RuntimeStatus::kPending:
      return "pending";
    case TaskScheduler::RuntimeStatus::kQueued:
      return "queued";
    case TaskScheduler::RuntimeStatus::kRunning:
      return "running";
    case TaskScheduler::RuntimeStatus::kCompleted:
      return "completed";
    case TaskScheduler::RuntimeStatus::kFailed:
      return "failed";
    case TaskScheduler::RuntimeStatus::kCanceled:
      return "canceled";
  }

  return "unknown";
}

std::string QuoteDot(const std::string& value) {
  std::string result;
  result.reserve(value.size());
  for (char ch : value) {
    if (ch == '"') {
      result += "\\\"";
    } else {
      result.push_back(ch);
    }
  }
  return result;
}

}  // namespace

std::vector<TaskDefinition> LoadTasksFromJson(const std::string& path) {
  json::Value root = json::Parse(json::ReadFile(path));
  const json::Value::Array* tasks_array = nullptr;

  if (root.isArray()) {
    tasks_array = &root.asArray();
  } else if (root.isObject() && root.hasKey("tasks")) {
    const json::Value& tasks_value = root.at("tasks");
    if (!tasks_value.isArray()) {
      throw std::runtime_error("field 'tasks' must be an array");
    }
    tasks_array = &tasks_value.asArray();
  } else {
    throw std::runtime_error("JSON root must be an array or an object containing 'tasks'");
  }

  std::vector<TaskDefinition> tasks;
  tasks.reserve(tasks_array->size());

  for (const json::Value& task_value : *tasks_array) {
    if (!task_value.isObject()) {
      throw std::runtime_error("each task must be a JSON object");
    }

    const auto& object = task_value.asObject();
    TaskDefinition task;

    if (!task_value.hasKey("id") || !task_value.at("id").isString()) {
      throw std::runtime_error("task field 'id' must be a string");
    }
    if (!task_value.hasKey("name") || !task_value.at("name").isString()) {
      throw std::runtime_error("task field 'name' must be a string");
    }
    if (!task_value.hasKey("priority")) {
      throw std::runtime_error("task field 'priority' is required");
    }
    if (!task_value.hasKey("duration_ms")) {
      throw std::runtime_error("task field 'duration_ms' is required");
    }

    task.id = task_value.at("id").asString();
    task.name = task_value.at("name").asString();
    task.priority = RequireInt(task_value.at("priority"), "priority");
    task.duration_ms = RequireInt(task_value.at("duration_ms"), "duration_ms");
    task.fail_probability = OptionalDouble(object, "fail_probability", 0.0);

    auto depends_on_it = object.find("depends_on");
    if (depends_on_it != object.end()) {
      if (!depends_on_it->second.isArray()) {
        throw std::runtime_error("field 'depends_on' must be an array");
      }
      for (const json::Value& dependency : depends_on_it->second.asArray()) {
        if (!dependency.isString()) {
          throw std::runtime_error("dependency IDs must be strings");
        }
        task.depends_on.push_back(dependency.asString());
      }
    }

    tasks.push_back(std::move(task));
  }

  return tasks;
}

std::string FormatSystemTime(std::chrono::system_clock::time_point time_point) {
  using namespace std::chrono;

  const auto millis = duration_cast<milliseconds>(time_point.time_since_epoch()) % 1000;
  const std::time_t wall_time = system_clock::to_time_t(time_point);
  std::tm calendar_time{};
#if defined(_WIN32)
  localtime_s(&calendar_time, &wall_time);
#else
  localtime_r(&wall_time, &calendar_time);
#endif

  std::ostringstream output;
  output << std::put_time(&calendar_time, "%Y-%m-%d %H:%M:%S") << '.' << std::setw(3) << std::setfill('0')
         << millis.count();
  return output.str();
}

TaskScheduler::TaskScheduler(std::vector<TaskDefinition> tasks) : tasks_(std::move(tasks)) {
  for (std::size_t index = 0; index < tasks_.size(); ++index) {
    const auto inserted = index_by_id_.emplace(tasks_[index].id, static_cast<int>(index));
    if (!inserted.second) {
      throw std::runtime_error("duplicate task id: " + tasks_[index].id);
    }
  }
}

void TaskScheduler::Validate() const {
  for (const TaskDefinition& task : tasks_) {
    if (task.priority < 1) {
      throw std::runtime_error("task priority must be >= 1 for task: " + task.id);
    }
    if (task.duration_ms < 0) {
      throw std::runtime_error("task duration must be >= 0 for task: " + task.id);
    }
    if (task.fail_probability < 0.0 || task.fail_probability > 1.0) {
      throw std::runtime_error("task fail_probability must be between 0.0 and 1.0 for task: " + task.id);
    }
    for (const std::string& dependency_id : task.depends_on) {
      if (index_by_id_.find(dependency_id) == index_by_id_.end()) {
        throw std::runtime_error("task '" + task.id + "' depends on unknown task '" + dependency_id + "'");
      }
    }
  }

  (void)TopologicalOrder();
}

std::vector<std::string> TaskScheduler::TopologicalOrder() const {
  std::vector<int> indegree(tasks_.size(), 0);
  std::vector<std::vector<int>> adjacency(tasks_.size());

  for (std::size_t index = 0; index < tasks_.size(); ++index) {
    indegree[index] = static_cast<int>(tasks_[index].depends_on.size());
    for (const std::string& dependency_id : tasks_[index].depends_on) {
      adjacency[index_by_id_.at(dependency_id)].push_back(static_cast<int>(index));
    }
  }

  std::queue<int> ready;
  for (std::size_t index = 0; index < indegree.size(); ++index) {
    if (indegree[index] == 0) {
      ready.push(static_cast<int>(index));
    }
  }

  std::vector<std::string> ordered_ids;
  ordered_ids.reserve(tasks_.size());

  while (!ready.empty()) {
    const int current = ready.front();
    ready.pop();
    ordered_ids.push_back(tasks_[current].id);

    for (int dependent : adjacency[current]) {
      --indegree[dependent];
      if (indegree[dependent] == 0) {
        ready.push(dependent);
      }
    }
  }

  if (ordered_ids.size() != tasks_.size()) {
    std::vector<std::string> blocked;
    for (std::size_t index = 0; index < indegree.size(); ++index) {
      if (indegree[index] > 0) {
        blocked.push_back(tasks_[index].id);
      }
    }

    std::ostringstream message;
    message << "circular dependency detected involving tasks: ";
    for (std::size_t index = 0; index < blocked.size(); ++index) {
      if (index > 0) {
        message << ", ";
      }
      message << blocked[index];
    }
    throw std::runtime_error(message.str());
  }

  return ordered_ids;
}

CriticalPathInfo TaskScheduler::ComputeCriticalPath() const {
  const std::vector<std::string> topo_ids = TopologicalOrder();
  std::vector<std::int64_t> best_length(tasks_.size(), 0);
  std::vector<int> predecessor(tasks_.size(), -1);

  for (const std::string& task_id : topo_ids) {
    const int index = index_by_id_.at(task_id);
    std::int64_t longest_dependency = 0;
    int longest_parent = -1;

    for (const std::string& dependency_id : tasks_[index].depends_on) {
      const int dependency_index = index_by_id_.at(dependency_id);
      if (best_length[dependency_index] > longest_dependency) {
        longest_dependency = best_length[dependency_index];
        longest_parent = dependency_index;
      }
    }

    best_length[index] = longest_dependency + tasks_[index].duration_ms;
    predecessor[index] = longest_parent;
  }

  int tail = 0;
  for (std::size_t index = 1; index < best_length.size(); ++index) {
    if (best_length[index] > best_length[tail]) {
      tail = static_cast<int>(index);
    }
  }

  std::vector<std::string> path;
  for (int current = tail; current != -1; current = predecessor[current]) {
    path.push_back(tasks_[current].id);
  }
  std::reverse(path.begin(), path.end());

  return CriticalPathInfo{best_length.empty() ? 0 : best_length[tail], std::move(path)};
}

void TaskScheduler::WriteDotFile(const std::string& path) const {
  std::ofstream output(path);
  if (!output.is_open()) {
    throw std::runtime_error("failed to open DOT output file: " + path);
  }

  output << "digraph TaskGraph {\n";
  output << "  rankdir=LR;\n";
  output << "  node [shape=box, style=rounded];\n";

  for (const TaskDefinition& task : tasks_) {
    output << "  \"" << QuoteDot(task.id) << "\" [label=\"" << QuoteDot(task.id) << "\\nP" << task.priority << "\\n"
           << task.duration_ms << "ms\"];\n";
  }

  for (const TaskDefinition& task : tasks_) {
    for (const std::string& dependency_id : task.depends_on) {
      output << "  \"" << QuoteDot(dependency_id) << "\" -> \"" << QuoteDot(task.id) << "\";\n";
    }
  }

  output << "}\n";
}

bool TaskScheduler::ReadyTaskCompare::operator()(const ReadyTask& left, const ReadyTask& right) const {
  if (left.priority != right.priority) {
    return left.priority > right.priority;
  }
  return left.enqueue_order > right.enqueue_order;
}

ExecutionReport TaskScheduler::Execute(const SchedulerOptions& options) {
  if (options.workers <= 0) {
    throw std::runtime_error("worker count must be >= 1");
  }
  if (options.max_retries < 0) {
    throw std::runtime_error("retry count must be >= 0");
  }

  Validate();

  std::vector<RuntimeTask> runtime_tasks(tasks_.size());
  for (std::size_t index = 0; index < tasks_.size(); ++index) {
    runtime_tasks[index].definition = tasks_[index];
    runtime_tasks[index].remaining_dependencies = static_cast<int>(tasks_[index].depends_on.size());
  }
  for (std::size_t index = 0; index < tasks_.size(); ++index) {
    for (const std::string& dependency_id : tasks_[index].depends_on) {
      runtime_tasks[index_by_id_.at(dependency_id)].dependents.push_back(static_cast<int>(index));
    }
  }

  const CriticalPathInfo critical_path = ComputeCriticalPath();

  std::priority_queue<ReadyTask, std::vector<ReadyTask>, ReadyTaskCompare> ready_queue;
  std::mutex mutex;
  std::condition_variable condition;
  std::size_t enqueue_order = 0;
  int terminal_count = 0;
  bool stop = false;
  const auto wall_clock_start = Clock::now();

  auto now_system = []() { return std::chrono::system_clock::now(); };

  auto mark_terminal = [&](RuntimeTask& task, RuntimeStatus status) {
    if (task.status == RuntimeStatus::kCompleted || task.status == RuntimeStatus::kFailed ||
        task.status == RuntimeStatus::kCanceled) {
      return false;
    }
    task.status = status;
    task.terminal_end = now_system();
    ++terminal_count;
    return true;
  };

  std::function<void(int)> cancel_downstream = [&](int failed_index) {
    std::vector<int> stack(runtime_tasks[failed_index].dependents.begin(), runtime_tasks[failed_index].dependents.end());

    while (!stack.empty()) {
      const int current = stack.back();
      stack.pop_back();
      RuntimeTask& task = runtime_tasks[current];
      if (task.status == RuntimeStatus::kCompleted || task.status == RuntimeStatus::kFailed ||
          task.status == RuntimeStatus::kCanceled) {
        continue;
      }

      if (mark_terminal(task, RuntimeStatus::kCanceled)) {
        std::ostringstream message;
        message << "CANCEL task_id=" << task.definition.id << " reason=upstream_failure";
        std::cout << '[' << FormatSystemTime(*task.terminal_end) << "] " << message.str() << '\n';
      }

      for (int dependent : task.dependents) {
        stack.push_back(dependent);
      }
    }
  };

  auto enqueue_ready_task = [&](int index) {
    runtime_tasks[index].status = RuntimeStatus::kQueued;
    ready_queue.push(ReadyTask{index, runtime_tasks[index].definition.priority, enqueue_order++});
  };

  {
    std::lock_guard<std::mutex> lock(mutex);
    for (std::size_t index = 0; index < runtime_tasks.size(); ++index) {
      if (runtime_tasks[index].remaining_dependencies == 0) {
        enqueue_ready_task(static_cast<int>(index));
      }
    }
  }

  auto worker = [&](int worker_index) {
    std::mt19937 rng(options.seed.has_value() ? (*options.seed + static_cast<std::uint32_t>(worker_index * 7919U))
                                             : std::random_device{}());
    std::uniform_real_distribution<double> distribution(0.0, 1.0);

    while (true) {
      ReadyTask next;
      {
        std::unique_lock<std::mutex> lock(mutex);
        condition.wait(lock, [&] { return stop || !ready_queue.empty(); });
        if (stop && ready_queue.empty()) {
          return;
        }

        next = ready_queue.top();
        ready_queue.pop();
        RuntimeTask& task = runtime_tasks[next.task_index];
        task.status = RuntimeStatus::kRunning;
        ++task.attempts;
        const auto attempt_start = now_system();
        if (!task.first_start.has_value()) {
          task.first_start = attempt_start;
        }

        std::ostringstream message;
        message << "START task_id=" << task.definition.id << " name=\"" << task.definition.name << "\" priority="
                << task.definition.priority << " attempt=" << task.attempts;
        std::cout << '[' << FormatSystemTime(attempt_start) << "] " << message.str() << '\n';
      }

      RuntimeTask& task = runtime_tasks[next.task_index];
      std::this_thread::sleep_for(std::chrono::milliseconds(task.definition.duration_ms));
      const bool succeeded = distribution(rng) >= task.definition.fail_probability;

      std::unique_lock<std::mutex> lock(mutex);
      RuntimeTask& current = runtime_tasks[next.task_index];
      const auto finish_time = now_system();

      if (succeeded) {
        current.status = RuntimeStatus::kCompleted;
        current.terminal_end = finish_time;
        ++terminal_count;

        std::ostringstream message;
        message << "COMPLETE task_id=" << current.definition.id << " status=success attempt=" << current.attempts;
        std::cout << '[' << FormatSystemTime(finish_time) << "] " << message.str() << '\n';

        for (int dependent : current.dependents) {
          RuntimeTask& dependent_task = runtime_tasks[dependent];
          if (dependent_task.status == RuntimeStatus::kCompleted || dependent_task.status == RuntimeStatus::kFailed ||
              dependent_task.status == RuntimeStatus::kCanceled) {
            continue;
          }
          --dependent_task.remaining_dependencies;
          if (dependent_task.remaining_dependencies == 0) {
            enqueue_ready_task(dependent);
          }
        }
      } else if (current.attempts <= options.max_retries) {
        current.status = RuntimeStatus::kQueued;
        ready_queue.push(ReadyTask{next.task_index, current.definition.priority, enqueue_order++});

        std::ostringstream message;
        message << "RETRY task_id=" << current.definition.id << " status=failed attempt=" << current.attempts
                << " remaining_retries=" << (options.max_retries - current.attempts + 1);
        std::cout << '[' << FormatSystemTime(finish_time) << "] " << message.str() << '\n';
      } else {
        current.status = RuntimeStatus::kFailed;
        current.terminal_end = finish_time;
        ++terminal_count;

        std::ostringstream message;
        message << "COMPLETE task_id=" << current.definition.id << " status=failed attempt=" << current.attempts;
        std::cout << '[' << FormatSystemTime(finish_time) << "] " << message.str() << '\n';

        cancel_downstream(next.task_index);
      }

      if (terminal_count == static_cast<int>(runtime_tasks.size())) {
        stop = true;
      }

      lock.unlock();
      condition.notify_all();
    }
  };

  std::vector<std::thread> threads;
  threads.reserve(options.workers);
  {
    std::lock_guard<std::mutex> lock(mutex);
    condition.notify_all();
  }
  for (int index = 0; index < options.workers; ++index) {
    threads.emplace_back(worker, index);
  }

  {
    std::unique_lock<std::mutex> lock(mutex);
    condition.notify_all();
    condition.wait(lock, [&] { return stop; });
  }

  for (std::thread& thread : threads) {
    if (thread.joinable()) {
      thread.join();
    }
  }

  ExecutionReport report;
  report.critical_path = critical_path;
  report.wall_clock_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - wall_clock_start).count();

  bool all_succeeded = true;
  report.tasks.reserve(runtime_tasks.size());
  for (const RuntimeTask& task : runtime_tasks) {
    TaskReport task_report;
    task_report.id = task.definition.id;
    task_report.name = task.definition.name;
    task_report.priority = task.definition.priority;
    task_report.attempts = task.attempts;
    task_report.status = StatusToString(task.status);
    if (task.first_start.has_value()) {
      task_report.start_time = FormatSystemTime(*task.first_start);
    }
    if (task.terminal_end.has_value()) {
      task_report.end_time = FormatSystemTime(*task.terminal_end);
    }
    if (task.status != RuntimeStatus::kCompleted) {
      all_succeeded = false;
    }
    report.tasks.push_back(std::move(task_report));
  }

  report.all_succeeded = all_succeeded;
  return report;
}
