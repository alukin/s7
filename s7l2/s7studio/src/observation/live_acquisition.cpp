// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "observation/live_acquisition.hpp"
#include <QPointF>
#include <QRegularExpression>
#include <boost/multiprecision/cpp_int.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace s7studio::observation {
std::optional<std::size_t> LiveFrame::nearest(double time) const
{
    if (times.empty() || !std::isfinite(time) || time < times.front() || time > times.back()) return {};
    const auto it = std::lower_bound(times.begin(), times.end(), time);
    auto i = static_cast<std::size_t>(it - times.begin());
    if (i > 0 && (i == times.size() || time - times[i-1] <= times[i] - time)) --i;
    return i;
}
QList<QPointF> LiveFrame::envelope(std::size_t channel, std::size_t buckets, double lower, double upper) const
{
    QList<QPointF> result;
    if (channel >= static_cast<std::size_t>(channels.size()) || times.empty()) return result;
    const auto stride = static_cast<std::size_t>(channels.size());
    if (upper < plottedTime(0) || lower > plottedTime(times.size()-1) || lower > upper) return result;
    auto bound = [&](double value, bool inclusive) {
        std::size_t lo = 0, hi = times.size();
        while (lo < hi) { const auto mid = (lo+hi)/2; if (plottedTime(mid) < value || (inclusive && plottedTime(mid) == value)) lo = mid+1; else hi = mid; }
        return lo;
    };
    auto first = bound(lower, false), last = bound(upper, true);
    if (first > 0) --first; // Preserve line intersections with viewport boundaries.
    if (last < times.size()) ++last;
    const auto bucketSize = std::max<std::size_t>(1, (last - first + std::max<std::size_t>(1, buckets) - 1) / std::max<std::size_t>(1, buckets));
    // Invalid/gapped intervals must be segmented by the renderer. Do not reduce
    // them into a misleading continuous line.
    for (std::size_t i = 0; i < times.size(); ++i)
        if (!std::isfinite(values[i*stride+channel]) || (!timeEnvelope && i && steps[i] != steps[i-1]+1) || envelopeGaps || envelopeInvalid[channel]) return {};
    for (std::size_t begin = first; begin < last; begin += bucketSize) {
        const auto end = std::min(last, begin + bucketSize);
        auto lo = begin, hi = begin;
        for (auto i = begin; i < end; ++i) {
            const double v = values[i*stride+channel];
            if (v < values[lo*stride+channel]) lo = i;
            if (v > values[hi*stride+channel]) hi = i;
        }
        // Include bucket endpoints; extrema stay in chronological order.
        std::size_t indices[]{begin, lo, hi, end-1};
        std::sort(std::begin(indices), std::end(indices));
        auto previous = times.size();
        for (auto i : indices) if (i != previous) {
            result.push_back({plottedTime(i), values[i*stride+channel]}); previous = i;
        }
    }
    return result;
}
LiveAcquisition::LiveAcquisition(std::uint64_t id, double dt, QVector<LiveChannel> channels, QJsonObject provenance, std::uint64_t rateNumerator, std::uint64_t rateDenominator)
    : runId_(id), dt_(dt), rateNumerator_(rateNumerator), rateDenominator_(rateDenominator), channels_(std::move(channels)), provenance_(std::move(provenance))
{
    if (!std::isfinite(dt) || dt <= 0 || !rateDenominator || channels_.isEmpty() || channels_.size() > static_cast<qsizetype>(maxChannels))
        throw std::invalid_argument("Live acquisition requires a positive dt and 1–8 channels.");
    steps_.resize(storagePositions); times_.resize(storagePositions);
    values_.resize(storagePositions * static_cast<std::size_t>(channels_.size()));
    timeBuckets_.resize(timePositionBudget/(2*static_cast<std::size_t>(channels_.size())+2));
    if (!setTimeSpan(timeSpan_)) throw std::invalid_argument("Model dt cannot represent the Time display span.");
    for (auto& bank : triggerBanks_) {
        bank.steps.resize(maxPositions); bank.times.resize(maxPositions);
        bank.values.resize(maxPositions*static_cast<std::size_t>(channels_.size()));
    }
}
void LiveAcquisition::append(std::int64_t step, double time, std::span<const double> values)
{
    append(std::span<const std::int64_t>(&step, 1), std::span<const double>(&time, 1), values);
}
void LiveAcquisition::append(std::span<const std::int64_t> steps, std::span<const double> times, std::span<const double> values)
{
    // A block of frames under one lock; values[frame * channels + channel].
    const auto width = static_cast<std::size_t>(channels_.size());
    if (times.size() != steps.size() || values.size() != steps.size() * width)
        throw std::invalid_argument("Invalid live acquisition frame.");
    std::lock_guard lock(mutex_);
    if (finished_) throw std::logic_error("Live acquisition is finished.");
    for (std::size_t frame = 0; frame < steps.size(); ++frame)
        appendLocked(steps[frame], times[frame], values.subspan(frame * width, width));
}
void LiveAcquisition::appendLocked(std::int64_t step, double time, std::span<const double> values)
{
    if (!std::isfinite(time)) throw std::invalid_argument("Invalid live acquisition frame.");
    bool gap = false;
    if (received_) {
        const auto previous = static_cast<std::size_t>((received_-1) % storagePositions);
        if (step <= steps_[previous] || time <= times_[previous]) throw std::invalid_argument("Live steps/time must increase.");
        gap = step != steps_[previous]+1;
        if (gap) ++gaps_;
    }
    const auto slot = static_cast<std::size_t>(received_ % storagePositions);
    steps_[slot] = step; times_[slot] = time;
    std::copy(values.begin(), values.end(), values_.begin() + static_cast<std::ptrdiff_t>(slot*values.size()));
    ++received_; count_ = std::min(count_ + 1, capacity_);
    appendTimeLocked(step, time, values, gap);
    appendTriggerLocked(step, time, values, gap);
}
bool LiveAcquisition::setCapacity(std::size_t capacity)
{
    if (capacity < 2 || capacity > maxPositions) return false;
    std::lock_guard lock(mutex_);
    if (capacity != capacity_) { capacity_ = capacity; count_ = std::min(count_, capacity); ++generation_; resetTriggerLocked(true); }
    return true;
}
bool LiveAcquisition::setDuration(const QString& seconds, QString* error)
{
    using boost::multiprecision::cpp_int;
    auto fail = [&] { if (error) *error = QStringLiteral("Enter a positive decimal duration fitting 2–65536 samples at this run's rate."); return false; };
    if (error) error->clear();
    if (!rateNumerator_ || seconds.size() > 80) return fail();
    static const QRegularExpression decimal(QStringLiteral(R"(^([0-9]+)(?:\.([0-9]*))?(?:[eE]([+-]?[0-9]{1,2}))?$)"));
    const auto match = decimal.match(seconds.trimmed());
    if (!match.hasMatch()) return fail();
    const auto digits = match.captured(1) + match.captured(2);
    cpp_int numerator = 0, denominator = rateDenominator_;
    for (const auto c : digits) { numerator *= 10; numerator += c.digitValue(); }
    if (numerator == 0) return fail();
    numerator *= rateNumerator_;
    const int exponent = match.captured(3).toInt() - static_cast<int>(match.captured(2).size());
    if (exponent < -100 || exponent > 100) return fail();
    for (int i = 0; i < std::abs(exponent); ++i) { if (exponent < 0) denominator *= 10; else numerator *= 10; }
    const cpp_int capacity = (numerator + denominator - 1) / denominator + 1;
    if (capacity < 2 || capacity > maxPositions) return fail();
    return setCapacity(capacity.convert_to<std::size_t>());
}
std::size_t LiveAcquisition::capacity() const { std::lock_guard lock(mutex_); return capacity_; }
LiveStatus LiveAcquisition::status() const { std::lock_guard lock(mutex_); return {finished_, error_, received_}; }
std::size_t LiveAcquisition::allocatedBytes() const
{
    std::lock_guard lock(mutex_);
    auto bytes = timeBuckets_.capacity()*sizeof(TimeBucket) + steps_.capacity()*sizeof(std::int64_t) + (times_.capacity()+values_.capacity())*sizeof(double);
    for (const auto& bank : triggerBanks_) bytes += bank.steps.capacity()*sizeof(std::int64_t)+(bank.times.capacity()+bank.values.capacity())*sizeof(double);
    return bytes;
}
LiveFrame LiveAcquisition::snapshotHeaderLocked() const
{
    LiveFrame result;
    result.runId = runId_; result.generation = generation_; result.received = received_;
    result.evicted = received_ - count_; result.gaps = gaps_; result.capacity = capacity_;
    result.finished = finished_; result.error = error_;
    return result;
}

std::optional<LiveFrame> LiveAcquisition::snapshot() const
{
    std::unique_lock lock(mutex_);
    auto header = snapshotHeaderLocked();
    lock.unlock();
    return copyRaw(std::move(header));
}

std::optional<LiveFrame> LiveAcquisition::copyRaw(LiveFrame result) const
{
    const auto first = result.evicted;
    const auto count = static_cast<std::size_t>(result.received - first);
    result.dt = dt_; result.rateNumerator = rateNumerator_; result.rateDenominator = rateDenominator_;
    result.channels = channels_; result.provenance = provenance_;
    result.steps.resize(count); result.times.resize(count);
    const auto width = static_cast<std::size_t>(channels_.size());
    result.values.resize(count*width);
    for (std::size_t offset = 0; offset < count; offset += 256) {
        std::lock_guard lock(mutex_);
        // A resize/eviction invalidates this request; never mix windows.
        if (generation_ != result.generation || received_ > first + offset + storagePositions) return {};
        const auto end = std::min(count, offset + 256);
        for (auto i = offset; i < end; ++i) {
            const auto slot = static_cast<std::size_t>((first+i) % storagePositions);
            result.steps[i] = steps_[slot]; result.times[i] = times_[slot];
            std::copy_n(values_.begin() + static_cast<std::ptrdiff_t>(slot*width), width,
                        result.values.begin() + static_cast<std::ptrdiff_t>(i*width));
        }
    }
    return result;
}
double fitLiveTimeSpan(double duration)
{
    const double decade = std::pow(10., std::floor(std::log10(duration)));
    for (const double mantissa : {1., 2., 5.}) {
        if (mantissa * decade >= duration * (1. - 1e-9)) return mantissa * decade;
    }
    return 10. * decade;
}

void LiveAcquisition::setPlannedDuration(double seconds)
{
    if (!std::isfinite(seconds) || seconds <= 0.) return;
    plannedDuration_ = seconds;
    setTimeSpan(std::min(defaultLiveTimeSpan, fitLiveTimeSpan(seconds)));
}

bool LiveAcquisition::setTimeSpan(double seconds)
{
    if (!std::isfinite(seconds) || seconds <= 0) return false;
    const auto width = static_cast<std::size_t>(channels_.size());
    const auto size = timePositionBudget / (2 * width + 2);
    const long double stride = std::max(1.L, std::ceil(static_cast<long double>(seconds)/(static_cast<long double>(dt_)*(size-1))));
    if (stride > static_cast<long double>(std::numeric_limits<std::uint64_t>::max()/2)) return false;
    const auto next = static_cast<std::uint64_t>(stride);
    std::vector<TimeBucket> snapshot;
    for (;;) {
        std::unique_lock lock(mutex_);
        if (timeReceived_ && seconds <= retainedTimeSpan_) {
            // A smaller viewport must update the displayed span without
            // discarding the wider history that a later zoom-out can use.
            timeSpan_ = seconds;
            return true;
        }
        if (!timeReceived_ || next == timeStride_) {
            if (timeSpan_ != seconds || timeStride_ != next) ++timeGeneration_;
            timeSpan_ = seconds;
            retainedTimeSpan_ = seconds;
            timeStride_ = next;
            return true;
        }
        if (snapshot.empty()) {
            lock.unlock();
            snapshot.resize(size);
            continue;
        }
        const auto generation = timeGeneration_;
        const auto start = timeReceived_;
        std::copy(timeBuckets_.begin(), timeBuckets_.end(), snapshot.begin());
        lock.unlock();
        struct Retained { TimeSample sample; bool gap; std::array<bool, maxChannels> invalid; };
        std::vector<Retained> retained;
        retained.reserve(timePositionBudget);
        for (const auto& bucket : snapshot) if (bucket.index != std::numeric_limits<std::uint64_t>::max()) {
            retained.push_back({bucket.first, bucket.gaps, bucket.invalid});
            retained.push_back({bucket.last, bucket.gaps, bucket.invalid});
            for (std::size_t c = 0; c < width; ++c) {
                retained.push_back({bucket.low[c], bucket.gaps, bucket.invalid});
                retained.push_back({bucket.high[c], bucket.gaps, bucket.invalid});
            }
        }
        std::ranges::sort(retained, {}, [](const Retained& p) { return p.sample.sequence; });
        std::vector<TimeBucket> rebuilt(size);
        std::optional<std::uint64_t> previous;
        for (const auto& point : retained) if (previous != point.sample.sequence) {
            storeTimeSample(rebuilt, next, point.sample, point.gap, point.invalid);
            previous = point.sample.sequence;
        }
        lock.lock();
        if (generation != timeGeneration_ || timeReceived_ - start >= storagePositions) continue;
        for (auto seq = start; seq < timeReceived_; ++seq) {
            const auto slot = seq % storagePositions;
            TimeSample point{seq, steps_[slot], times_[slot], {}};
            std::copy_n(values_.begin() + slot * width, width, point.values.begin());
            storeTimeSample(rebuilt, next, point, steps_[slot] != steps_[(seq-1) % storagePositions]+1, {});
        }
        timeBuckets_.swap(rebuilt);
        timeStride_ = next;
        timeSpan_ = seconds;
        retainedTimeSpan_ = seconds;
        ++timeGeneration_;
        lock.unlock();
        return true;
    }
}
double LiveAcquisition::timeSpan() const { std::lock_guard lock(mutex_); return timeSpan_; }
void LiveAcquisition::storeTimeSample(std::vector<TimeBucket>& buckets, std::uint64_t stride, const TimeSample& sample, bool gap, const std::array<bool, maxChannels>& invalid)
{
    const auto bucketIndex = sample.sequence/stride;
    auto& bucket = buckets[static_cast<std::size_t>(bucketIndex%buckets.size())];
    const auto width = static_cast<std::size_t>(channels_.size());
    if (bucket.index != bucketIndex) {
        bucket.index = bucketIndex; bucket.first = sample; bucket.gaps = false; bucket.invalid.fill(false);
        for (std::size_t c = 0; c < width; ++c) bucket.low[c] = bucket.high[c] = sample;
    }
    bucket.last = sample; bucket.gaps |= gap;
    for (std::size_t c = 0; c < width; ++c) {
        if (invalid[c] || !std::isfinite(sample.values[c])) bucket.invalid[c] = true;
        if (sample.values[c] < bucket.low[c].values[c]) bucket.low[c] = sample;
        if (sample.values[c] > bucket.high[c].values[c]) bucket.high[c] = sample;
    }
}
void LiveAcquisition::appendTimeLocked(std::int64_t step, double time, std::span<const double> values, bool gap)
{
    TimeSample sample; sample.sequence = received_-1; sample.step = step; sample.time = time;
    std::copy(values.begin(), values.end(), sample.values.begin());
    storeTimeSample(timeBuckets_, timeStride_, sample, gap, {}); timeReceived_ = received_;
}
LiveFrame LiveAcquisition::timeSnapshot(std::optional<LiveFrame>* raw) const
{
    const auto width = static_cast<std::size_t>(channels_.size());
    std::vector<TimeSample> positions;
    positions.reserve(timePositionBudget);
    LiveFrame frame, header;
    {
        std::lock_guard lock(mutex_);
        if (raw) header = snapshotHeaderLocked();
        frame.runId = runId_; frame.generation = timeGeneration_; frame.received = received_;
        frame.capacity = timePositionBudget; frame.finished = finished_; frame.error = error_; frame.gaps = gaps_;
        if (timeReceived_) {
            const auto count = (timeReceived_-1)/timeStride_+1;
            const auto first = count > timeBuckets_.size() ? count-timeBuckets_.size() : 0;
            const double cutoff = timeBuckets_[(count-1)%timeBuckets_.size()].last.time-retainedTimeSpan_;
            for (auto b = first; b < count; ++b) {
                const auto& bucket = timeBuckets_[b%timeBuckets_.size()];
                if (bucket.index != b || bucket.last.time < cutoff) continue;
                frame.envelopeGaps |= bucket.gaps;
                positions.push_back(bucket.first);
                positions.push_back(bucket.last);
                for (std::size_t c = 0; c < width; ++c) {
                    frame.envelopeInvalid[c] = frame.envelopeInvalid[c] || bucket.invalid[c];
                    positions.push_back(bucket.low[c]);
                    positions.push_back(bucket.high[c]);
                }
            }
        }
    }
    if (raw) *raw = copyRaw(std::move(header));
    frame.dt = dt_; frame.rateNumerator = rateNumerator_; frame.rateDenominator = rateDenominator_;
    frame.channels = channels_; frame.provenance = provenance_; frame.timeEnvelope = true;
    // Buckets are chronological. Order their extrema outside the acquisition lock.
    const auto group = 2*width+2;
    for (std::size_t i = 0; i < positions.size(); i += group)
        std::ranges::sort(std::span(positions).subspan(i, group), {}, &TimeSample::step);
    frame.steps.reserve(positions.size()); frame.times.reserve(positions.size()); frame.values.reserve(positions.size()*width);
    for (const auto& sample : positions) {
        if (!frame.steps.empty() && sample.step == frame.steps.back()) continue;
        if (frame.steps.empty()) frame.evicted = sample.sequence;
        frame.steps.push_back(sample.step); frame.times.push_back(sample.time);
        frame.values.insert(frame.values.end(), sample.values.begin(), sample.values.begin()+static_cast<std::ptrdiff_t>(width));
    }
    return frame;
}
void LiveAcquisition::finish(const QString& error)
{
    std::lock_guard lock(mutex_);
    if (!finished_) { if (collecting_) publishTriggerLocked(true); finished_ = true; error_ = error; }
}
} // namespace s7studio::observation
