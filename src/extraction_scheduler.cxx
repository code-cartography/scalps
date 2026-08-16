#include "extraction_scheduler.hxx"

#include <algorithm>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace scalps::detail {
namespace {

std::exception_ptr normalized_current_exception(std::size_t command_index) {
    try {
        throw;
    } catch (const std::exception &) {
        return std::current_exception();
    } catch (...) {
        return std::make_exception_ptr(std::runtime_error(
            "extraction command " + std::to_string(command_index) +
            " threw a non-standard exception"));
    }
}

void rethrow_lowest_exception(
    const std::vector<std::exception_ptr> &exceptions) {
    for (const auto &exception : exceptions) {
        if (exception) {
            std::rethrow_exception(exception);
        }
    }
}

class ThreadJoiner {
public:
    explicit ThreadJoiner(std::vector<std::thread> &threads)
        : threads_(threads) {}

    ~ThreadJoiner() {
        for (auto &thread : threads_) {
            if (thread.joinable()) {
                thread.join();
            }
        }
    }

    ThreadJoiner(const ThreadJoiner &) = delete;
    ThreadJoiner &operator=(const ThreadJoiner &) = delete;

private:
    std::vector<std::thread> &threads_;
};

} // namespace

std::size_t effective_extraction_worker_count(
    std::size_t command_count, std::size_t job_count,
    unsigned hardware_thread_count) {
    if (command_count == 0) {
        return 0;
    }
    const std::size_t resolved_job_count =
        job_count == 0 ? std::max<std::size_t>(hardware_thread_count, 1)
                       : job_count;
    return std::min(resolved_job_count, command_count);
}

std::vector<TranslationUnitExtractionResult> run_ordered_extraction_scheduler(
    std::size_t command_count, std::size_t job_count,
    unsigned hardware_thread_count,
    const ScheduledExtractionProgress &progress,
    const ScheduledExtractionOperation &operation) {
    std::vector<TranslationUnitExtractionResult> results(command_count);
    std::vector<std::exception_ptr> exceptions(command_count);
    const auto worker_count = effective_extraction_worker_count(
        command_count, job_count, hardware_thread_count);

    if (worker_count <= 1) {
        for (std::size_t command_index = 0; command_index < command_count;
             ++command_index) {
            try {
                if (progress) {
                    progress(command_index);
                }
            } catch (...) {
                exceptions[command_index] =
                    normalized_current_exception(command_index);
                continue;
            }
            try {
                results[command_index] = operation(command_index);
            } catch (...) {
                exceptions[command_index] =
                    normalized_current_exception(command_index);
            }
        }
        rethrow_lowest_exception(exceptions);
        return results;
    }

    std::mutex scheduler_mutex;
    std::size_t next_command_index = 0;
    bool stop = false;
    auto worker = [&] {
        while (true) {
            std::size_t command_index = 0;
            bool progress_failed = false;
            {
                std::lock_guard<std::mutex> lock(scheduler_mutex);
                if (stop || next_command_index == command_count) {
                    return;
                }
                command_index = next_command_index++;
                try {
                    if (progress) {
                        progress(command_index);
                    }
                } catch (...) {
                    exceptions[command_index] =
                        normalized_current_exception(command_index);
                    progress_failed = true;
                }
            }
            if (progress_failed) {
                continue;
            }
            try {
                results[command_index] = operation(command_index);
            } catch (...) {
                std::lock_guard<std::mutex> lock(scheduler_mutex);
                exceptions[command_index] =
                    normalized_current_exception(command_index);
            }
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(worker_count);
    {
        ThreadJoiner joiner(threads);
        try {
            for (std::size_t index = 0; index < worker_count; ++index) {
                threads.emplace_back(worker);
            }
        } catch (...) {
            {
                std::lock_guard<std::mutex> lock(scheduler_mutex);
                stop = true;
            }
            throw;
        }
    }

    rethrow_lowest_exception(exceptions);
    return results;
}

} // namespace scalps::detail
