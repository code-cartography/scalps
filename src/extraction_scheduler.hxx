#pragma once

#include "scalps/extraction.hxx"

#include <cstddef>
#include <functional>
#include <vector>

namespace scalps::detail {

using ScheduledExtractionProgress = std::function<void(std::size_t)>;
using ScheduledExtractionOperation =
    std::function<TranslationUnitExtractionResult(std::size_t)>;

std::size_t effective_extraction_worker_count(
    std::size_t command_count, std::size_t job_count,
    unsigned hardware_thread_count);

std::vector<TranslationUnitExtractionResult> run_ordered_extraction_scheduler(
    std::size_t command_count, std::size_t job_count,
    unsigned hardware_thread_count,
    const ScheduledExtractionProgress &progress,
    const ScheduledExtractionOperation &operation);

} // namespace scalps::detail
