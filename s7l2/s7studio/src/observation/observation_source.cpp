// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include <optional>
#include "observation/observation_source.hpp"
#include "observation/step_aligner.hpp"
#include <s7/signal_values.hpp>
#include <QDir>
#include <QTemporaryFile>
#include <QFileDevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <QIODevice>
#include <QTextStream>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <exception>
#include <stdexcept>

namespace s7studio::observation {
ObservationSource::ObservationSource(std::uint64_t runId, StorageOptions options)
    : runId_(runId), memoryLimit_(std::max(qsizetype(1), options.memoryLimit)),
      temporaryDirectory_(options.temporaryDirectory.isEmpty() ? QDir::tempPath() : options.temporaryDirectory),
      createStorage_(std::move(options.createStorage)), flushStorage_(std::move(options.flushStorage)) {}

ChannelId ObservationSource::channel(const QString& name, const QString& sourceType, bool storedWide)
{
    std::lock_guard lock(mutex_);
    if (auto it = ids_.constFind(name); it != ids_.cend()) return *it;
    const auto id = static_cast<ChannelId>(channels_.size());
    channels_.push_back({id, name, sourceType, storedWide});
    tails_.emplace_back();
    scopeOverviews_.emplace_back();
    ids_.insert(name, id);
    return id;
}
void ObservationSource::setProvenance(QJsonObject provenance)
{
    std::lock_guard lock(mutex_);
    if (provenanceSet_ || status_.samples || status_.finished)
        throw std::logic_error("Run provenance must be published once before capture.");
    scopeWindow_ = ModelTimeWindow::forRun(provenance);
    provenance_ = std::move(provenance);
    provenanceSet_ = true;
}
QJsonObject ObservationSource::provenance() const { std::lock_guard lock(mutex_); return provenance_; }
QVector<Channel> ObservationSource::channels() const { std::lock_guard lock(mutex_); return channels_; }
SourceStatus ObservationSource::status() const { std::lock_guard lock(mutex_); return status_; }
void ObservationSource::addCaptureLoss(std::uint64_t n) { std::lock_guard lock(mutex_); status_.captureDropped += n; }

QString ObservationSource::spill()
{
    if (createStorage_) file_ = createStorage_();
    else {
        auto temporary = std::make_unique<QTemporaryFile>(temporaryDirectory_ + QStringLiteral("/s7-observation-XXXXXX"));
        if (!temporary->open()) {
            return temporary->errorString();
        }
        file_ = std::move(temporary);
    }
    if (!file_ || !file_->isOpen() || !file_->isWritable() || file_->isSequential()) {
        const auto error = QStringLiteral("Observation storage is unavailable. ") + (file_ ? file_->errorString() : QString{});
        file_.reset(); return error;
    }
    // File I/O is serialized by storageMutex_; no QObject event delivery is used.
    // A retained source may outlive the worker and be released on the UI thread.
    if (file_->parent() || file_->thread() != QThread::currentThread()) {
        const auto error = QStringLiteral("Observation storage must be unparented and created by its producer.");
        file_.reset(); return error;
    }
    file_->moveToThread(nullptr);
    const auto bytes = memory_.size() * static_cast<qint64>(sizeof(Sample));
    if (file_->write(reinterpret_cast<const char*>(memory_.constData()), bytes) != bytes) {
        const auto error = QStringLiteral("Observation history write failed: ") + file_->errorString();
        file_.reset(); return error;
    }
    memory_.clear(); memory_.squeeze(); return {};
}
bool ObservationSource::append(const Sample& sample)
{
    return append(std::span<const Sample>(&sample, 1));
}
bool ObservationSource::append(const std::span<const Sample> samples)
{
    std::lock_guard journal(storageMutex_);
    std::unique_lock lock(mutex_);
    if (status_.finished || !status_.storageError.isEmpty()) return false;
    for (const auto& sample : samples) {
        if (sample.channel >= static_cast<ChannelId>(channels_.size())) {
            status_.storageError = QStringLiteral("Unknown observation channel."); return false;
        }
    }
    auto pending = samples;
    while (!pending.empty()) {
        if (!file_ && memory_.size() >= memoryLimit_) {
            lock.unlock();
            auto error = spill();
            lock.lock();
            if (!error.isEmpty()) { status_.storageError = std::move(error); return false; }
        }
        std::span<const Sample> chunk;
        if (file_) {
            // Every remaining sample goes to the file in one write.
            chunk = pending;
            const auto offset = static_cast<qint64>(status_.samples) * static_cast<qint64>(sizeof(Sample));
            const auto bytes = static_cast<qint64>(chunk.size_bytes());
            lock.unlock();
            if (file_->pos() != offset && !file_->seek(offset)) {
                lock.lock();
                status_.storageError = QStringLiteral("Observation history write failed: ") + file_->errorString(); return false;
            }
            const auto written = file_->write(reinterpret_cast<const char*>(chunk.data()), bytes);
            lock.lock();
            if (written != bytes) {
                // Keep the complete samples that did reach storage, as a
                // per-sample writer would have: the recording is a prefix.
                const auto kept = written > 0 ? static_cast<std::size_t>(written) / sizeof(Sample) : 0;
                for (const auto& sample : chunk.first(kept)) rememberSample(sample);
                status_.storageError = QStringLiteral("Observation history write failed: ") + file_->errorString(); return false;
            }
        } else {
            chunk = pending.first(std::min<std::size_t>(pending.size(), static_cast<std::size_t>(memoryLimit_ - memory_.size())));
            memory_.append(QList<Sample>(chunk.begin(), chunk.end()));
        }
        for (const auto& sample : chunk) rememberSample(sample);
        pending = pending.subspan(chunk.size());
    }
    return true;
}

void ObservationSource::rememberSample(const Sample& sample)
{
    auto& tail = tails_[sample.channel];
    const bool gap = scopeWindow_ && !tail.empty() &&
        (sample.step <= tail.back().second.step || sample.step - 1 != tail.back().second.step);
    if (tail.size() == static_cast<std::size_t>(tailPositions)) tail.pop_front();
    tail.emplace_back(status_.samples++, sample);
    if (!scopeWindow_ || !std::isfinite(sample.timeSeconds)) return;

    auto& bins = scopeOverviews_[sample.channel];
    const double width = scopeWindow_->span / scopeBuckets;
    const bool invalid = !std::isfinite(sample.value);
    if (bins.empty() || sample.timeSeconds - bins.back().first.timeSeconds >= width) {
        if (bins.size() == scopeBuckets + 1) bins.pop_front();
        bins.push_back({sample, sample, sample, sample, gap, invalid});
        return;
    }
    auto& bin = bins.back();
    if (sample.value < bin.minimum.value) bin.minimum = sample;
    if (sample.value > bin.maximum.value) bin.maximum = sample;
    bin.last = sample;
    bin.discontinuous |= gap || invalid;
}
bool ObservationSource::finish(bool stopped, const QString& runError)
{
    std::lock_guard journal(storageMutex_);
    std::unique_lock lock(mutex_);
    if (status_.finished) return !status_.incomplete();
    auto storageError = status_.storageError;
    lock.unlock();
    std::optional<std::uint64_t> stored;
    auto* file = dynamic_cast<QFileDevice*>(file_.get());
    try {
        const bool flushed = !file_ || (flushStorage_ ? flushStorage_(*file_) : !file || file->flush());
        if (!flushed) storageError = QStringLiteral("Observation history flush failed: ") + file_->errorString();
    } catch (const std::exception& ex) {
        storageError = QStringLiteral("Observation history flush failed: ") + QString::fromUtf8(ex.what());
    } catch (...) {
        storageError = QStringLiteral("Unknown observation history flush failure.");
    }
    if (file && !storageError.isEmpty()) {
        // A failed QFile flush leaves unwritten data in Qt's write buffer.
        // Reads/seeks would retry that flush and hide the valid on-disk prefix.
        // Closing discards the failed buffer; reopening read-only exposes only
        // complete records that actually reached the backing file.
        file_->close();
        if (file_->open(QIODevice::ReadOnly)) {
            stored = static_cast<std::uint64_t>(std::max(qint64(0), file_->size())) / sizeof(Sample);
        } else {
            storageError += QStringLiteral("; cannot reopen retained observation history: ") + file_->errorString();
        }
    }
    lock.lock();
    status_.storageError = std::move(storageError);
    if (stored) {
        const auto retained = std::min(status_.samples, *stored);
        status_.captureDropped += status_.samples - retained;
        status_.samples = retained;
        for (auto& tail : tails_) while (!tail.empty() && tail.back().first >= retained) tail.pop_back();
    }
    status_.runError = runError;
    status_.stopped = stopped;
    status_.finished = true;
    return !status_.incomplete();
}
Page ObservationSource::read(std::uint64_t cursor, qsizetype limit) const
{
    std::lock_guard journal(storageMutex_);
    std::unique_lock lock(mutex_);
    Page page; page.next = std::min(cursor, status_.samples);
    // Both the caller and the source bound each query, even for hostile limits.
    const auto count = static_cast<qsizetype>(std::min<std::uint64_t>(status_.samples - page.next,
        static_cast<std::uint64_t>(std::clamp(limit, qsizetype(0), qsizetype(16'384)))));
    lock.unlock();
    if (count == 0) return page;
    if (file_) {
        page.samples.resize(count);
        const auto bytes = count * static_cast<qint64>(sizeof(Sample));
        if (!file_->seek(static_cast<qint64>(page.next) * static_cast<qint64>(sizeof(Sample))) ||
            file_->read(reinterpret_cast<char*>(page.samples.data()), bytes) != bytes) {
            // The failure is this reader's: the recording itself is intact and
            // still accepting data, so it must not stop the run (observation
            // is not computation).
            page.samples.clear(); page.error = QStringLiteral("Cannot read observation history: ") + file_->errorString();
            return page;
        }
    } else page.samples = memory_.mid(static_cast<qsizetype>(page.next), count);
    page.next += static_cast<std::uint64_t>(count); return page;
}
TailSnapshot ObservationSource::tail(const QVector<ChannelId>& selection, qsizetype limit) const
{
    std::lock_guard lock(mutex_);
    TailSnapshot result; result.status = status_;
    const auto count = static_cast<std::size_t>(std::clamp(limit, qsizetype(0), tailPositions));
    for (auto channel : selection) {
        if (channel >= tails_.size()) throw std::invalid_argument("Unknown observation tail channel.");
        const auto& data = tails_[channel]; ChannelTail tail{channel, {}};
        const auto n = std::min(count, data.size()); tail.samples.reserve(static_cast<qsizetype>(n));
        for (auto i = data.end()-static_cast<std::ptrdiff_t>(n); i != data.end(); ++i) tail.samples.push_back(i->second);
        result.channels.push_back(std::move(tail));
    }
    return result;
}

std::optional<ScopeOverview> ObservationSource::scopeOverview(const QVector<ChannelId>& selection) const
{
    std::lock_guard lock(mutex_);
    // A failed flush may have truncated the journal. Use its pruned raw tail.
    if (!scopeWindow_ || !status_.storageError.isEmpty()) return std::nullopt;
    ScopeOverview result;
    result.snapshot.status = status_;
    double newest = 0.;
    for (const auto channel : selection) {
        const auto& bins = scopeOverviews_.at(channel);
        if (!bins.empty()) newest = std::max(newest, bins.back().last.timeSeconds);
    }
    const auto [start, end] = scopeWindow_->bounds(newest);
    result.startSeconds = start;
    result.endSeconds = end;
    for (const auto channel : selection) {
        ChannelTail overview{channel, {}};
        const auto& bins = scopeOverviews_[channel];
        overview.samples.reserve(static_cast<qsizetype>(4 * bins.size()));
        for (const auto& bin : bins) {
            if (bin.last.timeSeconds < result.startSeconds) continue;
            const auto breakTrace = [&](Sample position) {
                position.value = std::numeric_limits<double>::quiet_NaN();
                overview.samples.push_back(position);
            };
            if (bin.gapBefore) breakTrace(bin.first);
            if (bin.discontinuous) {
                overview.samples.push_back(bin.first);
                breakTrace(bin.last);
                if (bin.last.step != bin.first.step) overview.samples.push_back(bin.last);
                continue;
            }
            std::array points{bin.first, bin.minimum, bin.maximum, bin.last};
            std::ranges::sort(points, {}, &Sample::step);
            const auto duplicates = std::ranges::unique(points, {}, &Sample::step);
            for (auto point = points.begin(); point != duplicates.begin(); ++point) overview.samples.push_back(*point);
        }
        result.snapshot.channels.push_back(std::move(overview));
    }
    return result;
}
namespace {
void writeValue(QTextStream& stream, const Sample& sample, const Channel& channel)
{
    if (channel.storedWide) stream << QString::fromStdString(s7::format_binary128(sample.wideValue));
    else stream << sample.value;
}

void writeMetadata(QTextStream& stream, std::uint64_t runId, const SourceStatus& status, const QVector<Channel>& channels, const QJsonObject& provenance)
{
    QJsonArray types;
    for (const auto& channel : channels)
        types.append(QJsonObject{{"id", QString::number(channel.id)}, {"name", channel.name}, {"source_type", channel.sourceType},
                                 {"stored_type", channel.storedType()}});
    const auto metadata = QJsonDocument(QJsonObject{{"run_id", QString::number(runId)},
        {"samples", QString::number(status.samples)}, {"capture_dropped", QString::number(status.captureDropped)},
        {"incomplete", status.incomplete()}, {"finished", status.finished}, {"stopped", status.stopped},
        {"storage_error", status.storageError}, {"run_error", status.runError}, {"channels", types}, {"provenance", provenance}}).toJson(QJsonDocument::Compact);
    stream << "# s7_observation " << QString::fromUtf8(metadata) << '\n';
}
}
bool ObservationSource::writeCsv(QIODevice& output, const QVector<ChannelId>& selection, QString* error) const
{
    const auto snapshot = status();
    const auto metadata = channels();
    QTextStream stream(&output); stream.setRealNumberPrecision(std::numeric_limits<double>::max_digits10);
    writeMetadata(stream, runId_, snapshot, metadata, provenance());
    stream << "run,channel,step,time,value\n";
    std::uint64_t cursor = 0;
    while (cursor < snapshot.samples) {
        const auto page = read(cursor, static_cast<qsizetype>(std::min<std::uint64_t>(4096, snapshot.samples - cursor)));
        if (!page.error.isEmpty() || page.next == cursor) { if (error) *error = page.error; return false; }
        for (const auto& sample : page.samples) {
            if (!selection.isEmpty() && !selection.contains(sample.channel)) continue;
            auto name = metadata[sample.channel].name; name.replace('"', "\"\"");
            stream << runId_ << ",\"" << name << "\"," << sample.step << ',' << sample.timeSeconds << ',';
            writeValue(stream, sample, metadata[sample.channel]);
            stream << '\n';
        }
        cursor = page.next;
    }
    stream.flush();
    if (stream.status() != QTextStream::Ok) { if (error) *error = QStringLiteral("Observation CSV write failed."); return false; }
    return true;
}
namespace {
template <std::size_t N>
bool alignedCsv(const ObservationSource& source, QIODevice& output, const QVector<ChannelId>& inputs, QString* error)
{
    const auto snapshot = source.status();
    const auto channels = source.channels();
    for (auto channel : inputs) if (channel >= static_cast<ChannelId>(channels.size())) {
        if (error) *error = QStringLiteral("Unknown aligned input channel.");
        return false;
    }
    QTextStream stream(&output); stream.setRealNumberPrecision(std::numeric_limits<double>::max_digits10);
    writeMetadata(stream, source.runId(), snapshot, channels, source.provenance());
    stream << "run,step,time";
    for (auto channel : inputs) {
        auto name = channels[channel].name; name.replace('"', "\"\""); stream << ",\"" << name << "\"";
    }
    stream << '\n';
    StepAligner<N, Sample> aligner;
    std::uint64_t cursor = 0;
    while (cursor < snapshot.samples) {
        const auto page = source.read(cursor, static_cast<qsizetype>(std::min<std::uint64_t>(4096, snapshot.samples - cursor)));
        if (!page.error.isEmpty() || page.next == cursor) { if (error) *error = page.error; return false; }
        for (const auto& sample : page.samples) {
            const auto index = inputs.indexOf(sample.channel);
            if (index < 0) continue;
            if (const auto point = aligner.add(sample.step, static_cast<std::size_t>(index), sample)) {
                stream << source.runId() << ',' << sample.step << ',' << sample.timeSeconds;
                for (const auto& coordinate : *point) {
                    stream << ',';
                    writeValue(stream, coordinate, channels[coordinate.channel]);
                }
                stream << '\n';
            }
        }
        cursor = page.next;
    }
    stream.flush();
    if (stream.status() != QTextStream::Ok) { if (error) *error = QStringLiteral("Aligned CSV write failed."); return false; }
    return true;
}
}
bool ObservationSource::writeAlignedCsv(QIODevice& output, const QVector<ChannelId>& inputs, QString* error) const
{
    if (inputs.size() == 2 && inputs[0] != inputs[1]) return alignedCsv<2>(*this, output, inputs, error);
    if (inputs.size() == 3 && inputs[0] != inputs[1] && inputs[0] != inputs[2] && inputs[1] != inputs[2])
        return alignedCsv<3>(*this, output, inputs, error);
    if (error) *error = QStringLiteral("Aligned export requires two or three distinct inputs.");
    return false;
}
} // namespace s7studio::observation
