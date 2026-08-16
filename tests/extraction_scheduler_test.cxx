#include "extraction_scheduler.hxx"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "extraction scheduler test failed: " << message << '\n';
        std::exit(1);
    }
}

scalps::TranslationUnitExtractionResult result_for(std::size_t index) {
    scalps::TranslationUnitExtractionResult result;
    result.translation_unit = "unit-" + std::to_string(index);
    result.successful = true;
    return result;
}

void test_worker_count_resolution() {
    expect(scalps::detail::effective_extraction_worker_count(0, 8, 8) == 0,
           "empty input resolves to no workers");
    expect(scalps::detail::effective_extraction_worker_count(5, 0, 3) == 3,
           "automatic jobs use the injected hardware count");
    expect(scalps::detail::effective_extraction_worker_count(5, 0, 0) == 1,
           "an unknown hardware count resolves to one worker");
    expect(scalps::detail::effective_extraction_worker_count(2, 8, 8) == 2,
           "workers are capped by command count");
}

void test_parallel_overlap_and_ordered_progress() {
    std::mutex overlap_mutex;
    std::condition_variable overlap_changed;
    std::size_t active = 0;
    std::size_t started = 0;
    std::size_t maximum_active = 0;
    std::vector<std::size_t> progress_indexes;
    std::vector<unsigned char> progress_seen(4, 0);
    std::atomic<bool> operation_preceded_by_progress = true;

    const auto results = scalps::detail::run_ordered_extraction_scheduler(
        4, 2, 8,
        [&](std::size_t index) {
            progress_indexes.push_back(index);
            progress_seen[index] = 1;
        },
        [&](std::size_t index) {
            if (progress_seen[index] == 0) {
                operation_preceded_by_progress.store(false);
            }
            std::unique_lock<std::mutex> lock(overlap_mutex);
            ++active;
            ++started;
            maximum_active = std::max(maximum_active, active);
            overlap_changed.notify_all();
            overlap_changed.wait_for(lock, 2s, [&] { return started >= 2; });
            --active;
            overlap_changed.notify_all();
            return result_for(index);
        });

    expect(maximum_active == 2, "two requested workers overlap operations");
    expect(progress_indexes == std::vector<std::size_t>({0, 1, 2, 3}),
           "parallel progress follows command order exactly once");
    expect(operation_preceded_by_progress.load(),
           "progress is reported before each operation");
    for (std::size_t index = 0; index < results.size(); ++index) {
        expect(results[index].translation_unit ==
                   "unit-" + std::to_string(index),
               "results retain command-index order");
    }
}

void test_direct_paths_do_not_spawn_threads() {
    const auto caller = std::this_thread::get_id();
    std::size_t operation_count = 0;
    const auto empty = scalps::detail::run_ordered_extraction_scheduler(
        0, 8, 8, {}, [&](std::size_t index) {
            ++operation_count;
            return result_for(index);
        });
    expect(empty.empty() && operation_count == 0,
           "empty input performs no work");

    const auto single = scalps::detail::run_ordered_extraction_scheduler(
        1, 8, 8, {}, [&](std::size_t index) {
            expect(std::this_thread::get_id() == caller,
                   "single-command work remains on the caller thread");
            ++operation_count;
            return result_for(index);
        });
    expect(single.size() == 1 && operation_count == 1,
           "single-command input uses the direct path");

    std::atomic<std::size_t> active = 0;
    std::atomic<std::size_t> maximum_active = 0;
    const auto sequential = scalps::detail::run_ordered_extraction_scheduler(
        4, 1, 8, {}, [&](std::size_t index) {
            expect(std::this_thread::get_id() == caller,
                   "one-worker work remains on the caller thread");
            const auto now = active.fetch_add(1) + 1;
            maximum_active.store(std::max(maximum_active.load(), now));
            active.fetch_sub(1);
            return result_for(index);
        });
    expect(sequential.size() == 4 && maximum_active.load() == 1,
           "one worker never overlaps operations");
}

void test_worker_cap() {
    std::mutex mutex;
    std::condition_variable changed;
    std::size_t active = 0;
    std::size_t started = 0;
    std::set<std::thread::id> worker_ids;
    (void)scalps::detail::run_ordered_extraction_scheduler(
        2, 8, 8, {}, [&](std::size_t index) {
            std::unique_lock<std::mutex> lock(mutex);
            worker_ids.insert(std::this_thread::get_id());
            ++active;
            ++started;
            changed.notify_all();
            changed.wait_for(lock, 2s, [&] { return started == 2; });
            --active;
            changed.notify_all();
            return result_for(index);
        });
    expect(worker_ids.size() == 2,
           "worker creation is capped by command count");
}

void test_operation_exceptions_are_deterministic() {
    std::atomic<std::size_t> attempted = 0;
    try {
        (void)scalps::detail::run_ordered_extraction_scheduler(
            6, 3, 8, {}, [&](std::size_t index) {
                attempted.fetch_add(1);
                if (index == 0) {
                    std::this_thread::sleep_for(50ms);
                    throw std::runtime_error("lowest-index failure");
                }
                if (index == 3) {
                    throw std::runtime_error("earlier wall-clock failure");
                }
                return result_for(index);
            });
        expect(false, "operation exceptions must be rethrown");
    } catch (const std::runtime_error &error) {
        expect(std::string_view(error.what()) == "lowest-index failure",
               "the lowest command-index exception is selected");
    }
    expect(attempted.load() == 6,
           "workers claim remaining operations after exceptions");
}

void test_nonstandard_exception_is_normalized() {
    std::atomic<std::size_t> attempted = 0;
    try {
        (void)scalps::detail::run_ordered_extraction_scheduler(
            4, 2, 8, {}, [&](std::size_t index) {
                attempted.fetch_add(1);
                if (index == 1) {
                    throw 17;
                }
                return result_for(index);
            });
        expect(false, "non-standard exceptions must be rethrown");
    } catch (const std::runtime_error &error) {
        expect(std::string_view(error.what()) ==
                   "extraction command 1 threw a non-standard exception",
               "non-standard exceptions receive a deterministic message");
    }
    expect(attempted.load() == 4,
           "non-standard exceptions do not stop remaining work");
}

void test_progress_exceptions_follow_scheduler_rules() {
    std::mutex mutex;
    std::vector<std::size_t> operated;
    try {
        (void)scalps::detail::run_ordered_extraction_scheduler(
            5, 3, 8,
            [](std::size_t index) {
                if (index == 0) {
                    throw std::runtime_error("lowest progress failure");
                }
                if (index == 3) {
                    throw std::runtime_error("later progress failure");
                }
            },
            [&](std::size_t index) {
                std::lock_guard<std::mutex> lock(mutex);
                operated.push_back(index);
                return result_for(index);
            });
        expect(false, "progress exceptions must be rethrown");
    } catch (const std::runtime_error &error) {
        expect(std::string_view(error.what()) == "lowest progress failure",
               "progress uses lowest command-index exception selection");
    }
    std::sort(operated.begin(), operated.end());
    expect(operated == std::vector<std::size_t>({1, 2, 4}),
           "failed callbacks skip their unit but not remaining units");

    try {
        (void)scalps::detail::run_ordered_extraction_scheduler(
            3, 2, 8,
            [](std::size_t index) {
                if (index == 1) {
                    throw 17;
                }
            },
            result_for);
        expect(false, "non-standard progress exceptions must be rethrown");
    } catch (const std::runtime_error &error) {
        expect(std::string_view(error.what()) ==
                   "extraction command 1 threw a non-standard exception",
               "non-standard progress exceptions are normalized");
    }
}

} // namespace

int main() {
    test_worker_count_resolution();
    test_parallel_overlap_and_ordered_progress();
    test_direct_paths_do_not_spawn_threads();
    test_worker_cap();
    test_operation_exceptions_are_deterministic();
    test_nonstandard_exception_is_normalized();
    test_progress_exceptions_follow_scheduler_rules();
    std::cout << "extraction scheduler tests passed\n";
    return 0;
}
