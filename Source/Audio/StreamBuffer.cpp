#include "Audio/StreamBuffer.h"

#include <algorithm>
#include <cstring>

namespace schuimm {

StreamBuffer::StreamBuffer(std::size_t capacityFrames)
    : samples_(std::max<std::size_t>(capacityFrames, 1) * 2)
    , capacity_(std::max<std::size_t>(capacityFrames, 1))
{
}

std::size_t StreamBuffer::writableFrames() const noexcept
{
    const std::size_t written = write_.load(std::memory_order_relaxed);
    const std::size_t consumed = read_.load(std::memory_order_acquire);
    return capacity_ - (written - consumed);
}

std::size_t StreamBuffer::bufferedFrames() const noexcept
{
    return write_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire);
}

std::size_t StreamBuffer::write(const float* stereo, std::size_t frames) noexcept
{
    const std::size_t written = write_.load(std::memory_order_relaxed);
    const std::size_t count = std::min(frames, writableFrames());
    for (std::size_t done = 0; done < count;) {
        const std::size_t position = (written + done) % capacity_;
        const std::size_t run = std::min(count - done, capacity_ - position);
        std::memcpy(samples_.data() + position * 2, stereo + done * 2, run * 2 * sizeof(float));
        done += run;
    }
    // Release: the consumer sees the samples before it sees the new index.
    write_.store(written + count, std::memory_order_release);
    return count;
}

std::size_t StreamBuffer::read(float* out, std::size_t frames) noexcept
{
    const std::size_t consumed = read_.load(std::memory_order_relaxed);
    const bool finished = finished_.load(std::memory_order_acquire);
    const std::size_t available = write_.load(std::memory_order_acquire) - consumed;
    const std::size_t count = std::min(frames, available);
    if (count < frames && !finished) underruns_.fetch_add(1, std::memory_order_relaxed);
    for (std::size_t done = 0; done < count;) {
        const std::size_t position = (consumed + done) % capacity_;
        const std::size_t run = std::min(count - done, capacity_ - position);
        std::memcpy(out + done * 2, samples_.data() + position * 2, run * 2 * sizeof(float));
        done += run;
    }
    read_.store(consumed + count, std::memory_order_release);
    return count;
}

bool StreamBuffer::drained() const noexcept
{
    return finished_.load(std::memory_order_acquire) && bufferedFrames() == 0;
}

} // namespace schuimm
