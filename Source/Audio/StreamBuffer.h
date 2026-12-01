#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace schuimm {

// A single-producer, single-consumer ring of interleaved stereo frames for a streaming voice:
// the main thread decodes into it (AudioDevice::update), the audio thread reads from it
// (Mixer::mix). Neither side ever blocks or allocates after construction. Indices only grow;
// the position in the ring is the index modulo the capacity.
//
// The producer says when no more frames will come (finish()). Until then, a read that finds
// fewer frames than it wants is an underrun: it returns what there is, the rest stays silent,
// and the count goes up. Only a finished, empty buffer is over (drained()), so an underrun is
// never mistaken for the end of the recording.
class StreamBuffer {
public:
    explicit StreamBuffer(std::size_t capacityFrames);

    // --- Producer (main thread) ---
    [[nodiscard]] std::size_t writableFrames() const noexcept;
    // Appends min(frames, writableFrames()) frames; returns how many.
    std::size_t write(const float* stereo, std::size_t frames) noexcept;
    void finish() noexcept { finished_.store(true, std::memory_order_release); }

    // --- Consumer (audio thread) ---
    // Copies up to `frames` frames into `out`; counts an underrun when it finds too few before
    // finish().
    std::size_t read(float* out, std::size_t frames) noexcept;
    [[nodiscard]] bool drained() const noexcept;

    [[nodiscard]] std::size_t capacityFrames() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t bufferedFrames() const noexcept;
    [[nodiscard]] std::uint32_t underruns() const noexcept { return underruns_.load(std::memory_order_relaxed); }

private:
    std::vector<float> samples_;
    std::size_t capacity_;
    std::atomic<std::size_t> read_{0};  // Frames consumed (written by the consumer).
    std::atomic<std::size_t> write_{0}; // Frames produced (written by the producer).
    std::atomic<bool> finished_{false};
    std::atomic<std::uint32_t> underruns_{0};
};

} // namespace schuimm
