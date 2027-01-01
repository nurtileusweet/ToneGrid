#include "asset_loader.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

#include "audio_io.hpp"
#include "tonegrid/dsp/di_library.hpp"

namespace tonegrid::ui {

AssetLoader::AssetLoader()
    : worker_(&AssetLoader::worker_loop, this) {}

AssetLoader::~AssetLoader() {
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        stop_requested_ = true;
        job_queue_.clear();
    }
    queue_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::uint64_t AssetLoader::request_di_wav(std::wstring file_path, std::string display_name) {
    const std::uint64_t gen = latest_di_gen_.fetch_add(1, std::memory_order_acq_rel) + 1;
    pending_di_count_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        job_queue_.push_back(Job{
            .kind = JobKind::DiWav,
            .generation = gen,
            .file_path = std::move(file_path),
            .display_name = std::move(display_name),
            .sample_rate = 0.0,
        });
    }
    queue_cv_.notify_one();
    return gen;
}

std::uint64_t AssetLoader::request_ref_wav(std::wstring file_path, std::string display_name) {
    const std::uint64_t gen = latest_ref_gen_.fetch_add(1, std::memory_order_acq_rel) + 1;
    pending_ref_count_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        job_queue_.push_back(Job{
            .kind = JobKind::RefWav,
            .generation = gen,
            .file_path = std::move(file_path),
            .display_name = std::move(display_name),
            .sample_rate = 0.0,
        });
    }
    queue_cv_.notify_one();
    return gen;
}

std::uint64_t AssetLoader::request_spice_circuit(
    std::wstring file_path,
    std::string display_name,
    double sample_rate,
    std::size_t slot_index) {
    const std::size_t slot = std::min(slot_index, dsp::Engine::kMaxSpiceSlots - 1);
    const std::uint64_t gen = latest_spice_slot_gen_[slot].fetch_add(1, std::memory_order_acq_rel) + 1;
    pending_spice_count_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        job_queue_.push_back(Job{
            .kind = JobKind::SpiceCircuit,
            .generation = gen,
            .slot_index = slot,
            .file_path = std::move(file_path),
            .display_name = std::move(display_name),
            .sample_rate = sample_rate,
            .keep_existing_layout = false,
        });
    }
    queue_cv_.notify_one();
    return gen;
}

std::uint64_t AssetLoader::request_spice_json(
    std::string json_text,
    std::string display_name,
    double sample_rate,
    bool keep_existing_layout,
    std::size_t slot_index) {
    const std::size_t slot = std::min(slot_index, dsp::Engine::kMaxSpiceSlots - 1);
    const std::uint64_t gen = latest_spice_slot_gen_[slot].fetch_add(1, std::memory_order_acq_rel) + 1;
    pending_spice_count_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        job_queue_.push_back(Job{
            .kind = JobKind::SpiceJson,
            .generation = gen,
            .slot_index = slot,
            .inline_json = std::move(json_text),
            .display_name = std::move(display_name),
            .sample_rate = sample_rate,
            .keep_existing_layout = keep_existing_layout,
        });
    }
    queue_cv_.notify_one();
    return gen;
}

std::uint64_t AssetLoader::request_nam_model(
    std::wstring file_path,
    std::string display_name,
    double sample_rate) {
    const std::uint64_t gen = latest_nam_gen_.fetch_add(1, std::memory_order_acq_rel) + 1;
    pending_nam_count_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        job_queue_.push_back(Job{
            .kind = JobKind::NamModel,
            .generation = gen,
            .file_path = std::move(file_path),
            .display_name = std::move(display_name),
            .sample_rate = sample_rate,
        });
    }
    queue_cv_.notify_one();
    return gen;
}

std::uint64_t AssetLoader::request_ir_wav(
    std::wstring file_path,
    std::string display_name,
    double sample_rate) {
    const std::uint64_t gen = latest_ir_gen_.fetch_add(1, std::memory_order_acq_rel) + 1;
    pending_ir_count_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        job_queue_.push_back(Job{
            .kind = JobKind::IrWav,
            .generation = gen,
            .file_path = std::move(file_path),
            .display_name = std::move(display_name),
            .sample_rate = sample_rate,
        });
    }
    queue_cv_.notify_one();
    return gen;
}

void AssetLoader::invalidate_spice_requests() noexcept {
    for (auto& g : latest_spice_slot_gen_) {
        g.fetch_add(1, std::memory_order_acq_rel);
    }
}

void AssetLoader::invalidate_spice_slot(std::size_t slot_index) noexcept {
    if (slot_index < dsp::Engine::kMaxSpiceSlots) {
        latest_spice_slot_gen_[slot_index].fetch_add(1, std::memory_order_acq_rel);
    }
}

void AssetLoader::invalidate_nam_requests() noexcept {
    latest_nam_gen_.fetch_add(1, std::memory_order_acq_rel);
}

void AssetLoader::invalidate_ir_requests() noexcept {
    latest_ir_gen_.fetch_add(1, std::memory_order_acq_rel);
}

bool AssetLoader::is_loading_di() const noexcept {
    return pending_di_count_.load(std::memory_order_relaxed) > 0;
}

bool AssetLoader::is_loading_ref() const noexcept {
    return pending_ref_count_.load(std::memory_order_relaxed) > 0;
}

bool AssetLoader::is_loading_spice() const noexcept {
    return pending_spice_count_.load(std::memory_order_relaxed) > 0;
}

bool AssetLoader::is_loading_nam() const noexcept {
    return pending_nam_count_.load(std::memory_order_relaxed) > 0;
}

bool AssetLoader::is_loading_ir() const noexcept {
    return pending_ir_count_.load(std::memory_order_relaxed) > 0;
}

std::optional<DiLoadResult> AssetLoader::take_di_result() {
    std::unique_lock<std::mutex> lock(result_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !completed_di_.has_value()) {
        return std::nullopt;
    }
    auto res = std::move(completed_di_);
    completed_di_.reset();
    if (res->generation != latest_di_gen_.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return res;
}

std::optional<RefWavLoadResult> AssetLoader::take_ref_result() {
    std::unique_lock<std::mutex> lock(result_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !completed_ref_.has_value()) {
        return std::nullopt;
    }
    auto res = std::move(completed_ref_);
    completed_ref_.reset();
    if (res->generation != latest_ref_gen_.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return res;
}

std::optional<SpiceLoadResult> AssetLoader::take_spice_result() {
    std::unique_lock<std::mutex> lock(result_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return std::nullopt;
    }
    while (!completed_spice_queue_.empty()) {
        auto res = std::move(completed_spice_queue_.front());
        completed_spice_queue_.pop_front();
        const std::size_t slot = std::min(res.slot_index, dsp::Engine::kMaxSpiceSlots - 1);
        if (res.generation == latest_spice_slot_gen_[slot].load(std::memory_order_acquire)) {
            return res;
        }
    }
    return std::nullopt;
}

std::optional<NamLoadResult> AssetLoader::take_nam_result() {
    std::unique_lock<std::mutex> lock(result_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !completed_nam_.has_value()) {
        return std::nullopt;
    }
    auto res = std::move(completed_nam_);
    completed_nam_.reset();
    if (res->generation != latest_nam_gen_.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return res;
}

std::optional<IrLoadResult> AssetLoader::take_ir_result() {
    std::unique_lock<std::mutex> lock(result_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !completed_ir_.has_value()) {
        return std::nullopt;
    }
    auto res = std::move(completed_ir_);
    completed_ir_.reset();
    if (res->generation != latest_ir_gen_.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return res;
}

void AssetLoader::worker_loop() {
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [this]() {
                return stop_requested_ || !job_queue_.empty();
            });
            if (stop_requested_) {
                break;
            }
            job = std::move(job_queue_.front());
            job_queue_.pop_front();
        }

        switch (job.kind) {
        case JobKind::DiWav: {
            if (job.generation == latest_di_gen_.load(std::memory_order_acquire)) {
                DiLoadResult res;
                res.generation = job.generation;
                res.display_name = job.display_name;
                res.ok = load_wav_file_mono_f32(job.file_path, res.clip, res.error);
                if (res.ok && res.clip) {
                    dsp::normalize_clip_rms(*res.clip, -18.0f, -1.0f);
                }
                if (job.generation == latest_di_gen_.load(std::memory_order_acquire)) {
                    std::lock_guard<std::mutex> lock(result_mutex_);
                    completed_di_ = std::move(res);
                }
            }
            pending_di_count_.fetch_sub(1, std::memory_order_relaxed);
            break;
        }
        case JobKind::RefWav: {
            if (job.generation == latest_ref_gen_.load(std::memory_order_acquire)) {
                RefWavLoadResult res;
                res.generation = job.generation;
                res.display_name = job.display_name;
                res.ok = load_wav_file_mono_f32(job.file_path, res.clip, res.error);
                if (res.ok && res.clip) {
                    dsp::normalize_clip_rms(*res.clip, -16.0f, -1.0f);
                }
                if (job.generation == latest_ref_gen_.load(std::memory_order_acquire)) {
                    std::lock_guard<std::mutex> lock(result_mutex_);
                    completed_ref_ = std::move(res);
                }
            }
            pending_ref_count_.fetch_sub(1, std::memory_order_relaxed);
            break;
        }
        case JobKind::SpiceCircuit: {
            const std::size_t slot = std::min(job.slot_index, dsp::Engine::kMaxSpiceSlots - 1);
            if (job.generation == latest_spice_slot_gen_[slot].load(std::memory_order_acquire)) {
                SpiceLoadResult res;
                res.generation = job.generation;
                res.slot_index = slot;
                res.keep_existing_layout = job.keep_existing_layout;
                res.display_name = job.display_name;
                std::ifstream ifs(std::filesystem::path(job.file_path), std::ios::in | std::ios::binary);
                if (ifs.is_open()) {
                    std::ostringstream ss;
                    ss << ifs.rdbuf();
                    res.raw_json = ss.str();
                    res.ok = dsp::spice::SpiceProcessor::prepare_from_json(
                        res.raw_json, job.sample_rate, res.circuit, res.error);
                } else {
                    res.ok = false;
                    res.error = "Could not open circuit JSON file.";
                }
                if (job.generation == latest_spice_slot_gen_[slot].load(std::memory_order_acquire)) {
                    std::lock_guard<std::mutex> lock(result_mutex_);
                    std::erase_if(completed_spice_queue_, [slot](const SpiceLoadResult& old) {
                        return old.slot_index == slot;
                    });
                    completed_spice_queue_.push_back(std::move(res));
                }
            }
            pending_spice_count_.fetch_sub(1, std::memory_order_relaxed);
            break;
        }
        case JobKind::SpiceJson: {
            const std::size_t slot = std::min(job.slot_index, dsp::Engine::kMaxSpiceSlots - 1);
            if (job.generation == latest_spice_slot_gen_[slot].load(std::memory_order_acquire)) {
                SpiceLoadResult res;
                res.generation = job.generation;
                res.slot_index = slot;
                res.keep_existing_layout = job.keep_existing_layout;
                res.display_name = job.display_name;
                res.raw_json = job.inline_json;
                res.ok = dsp::spice::SpiceProcessor::prepare_from_json(
                    res.raw_json, job.sample_rate, res.circuit, res.error);
                if (job.generation == latest_spice_slot_gen_[slot].load(std::memory_order_acquire)) {
                    std::lock_guard<std::mutex> lock(result_mutex_);
                    std::erase_if(completed_spice_queue_, [slot](const SpiceLoadResult& old) {
                        return old.slot_index == slot;
                    });
                    completed_spice_queue_.push_back(std::move(res));
                }
            }
            pending_spice_count_.fetch_sub(1, std::memory_order_relaxed);
            break;
        }
        case JobKind::NamModel: {
            if (job.generation == latest_nam_gen_.load(std::memory_order_acquire)) {
                NamLoadResult res;
                res.generation = job.generation;
                res.display_name = job.display_name;
                res.ok = dsp::NamProcessor::prepare_from_file(
                    std::filesystem::path(job.file_path),
                    job.sample_rate,
                    res.model,
                    res.error);
                if (job.generation == latest_nam_gen_.load(std::memory_order_acquire)) {
                    std::lock_guard<std::mutex> lock(result_mutex_);
                    completed_nam_ = std::move(res);
                }
            }
            pending_nam_count_.fetch_sub(1, std::memory_order_relaxed);
            break;
        }
        case JobKind::IrWav: {
            if (job.generation == latest_ir_gen_.load(std::memory_order_acquire)) {
                IrLoadResult res;
                res.generation = job.generation;
                res.display_name = job.display_name;
                std::unique_ptr<dsp::DiClip> decoded;
                if (load_wav_file_mono_f32(job.file_path, decoded, res.error)) {
                    res.ok = dsp::IrConvolver::prepare_impulse(
                        std::move(decoded->samples),
                        decoded->sample_rate,
                        job.sample_rate,
                        res.ir,
                        res.error);
                } else {
                    res.ok = false;
                }
                if (job.generation == latest_ir_gen_.load(std::memory_order_acquire)) {
                    std::lock_guard<std::mutex> lock(result_mutex_);
                    completed_ir_ = std::move(res);
                }
            }
            pending_ir_count_.fetch_sub(1, std::memory_order_relaxed);
            break;
        }
        }
    }
}

} // namespace tonegrid::ui
