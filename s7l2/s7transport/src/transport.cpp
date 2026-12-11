// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/transport.hpp"
#include "ack_queue.hpp"
#include "stream_table_mutex.hpp"
#include "s7/tls_server_name.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <future>
#include <iterator>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <boost/asio/connect.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/thread_pool.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <zlib.h>
#include <openssl/evp.h>
#include <openssl/objects.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

namespace s7::transport {
namespace {

[[nodiscard]] auto normalize_ws_base_target(std::string target) -> std::string
{
    if (target.empty() || target == "/") {
        return {};
    }
    if (target.ends_with("/control")) {
        target.resize(target.size() - std::strlen("/control"));
    } else if (target.ends_with("/data")) {
        target.resize(target.size() - std::strlen("/data"));
    }
    if (target == "/") {
        return {};
    }
    return target;
}

[[nodiscard]] auto ws_target_for_path(const ParsedWebSocketUrl& parsed, const std::string_view suffix) -> std::string
{
    const auto base = normalize_ws_base_target(parsed.target);
    if (base.empty()) {
        return std::string(suffix);
    }
    return base + std::string(suffix);
}

[[nodiscard]] auto peer_certificate_from_x509(X509* certificate) -> PeerCertificate
{
    PeerCertificate info;

    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_len = 0;
    if (X509_digest(certificate, EVP_sha256(), digest, &digest_len) != 1) {
        throw std::runtime_error("Failed to compute certificate fingerprint.");
    }
    static constexpr char hex[] = "0123456789abcdef";
    for (unsigned int index = 0; index < digest_len; ++index) {
        info.fingerprint_sha256.push_back(hex[digest[index] >> 4]);
        info.fingerprint_sha256.push_back(hex[digest[index] & 0x0F]);
    }

    const auto names_deleter = [](GENERAL_NAMES* names) { GENERAL_NAMES_free(names); };
    std::unique_ptr<GENERAL_NAMES, decltype(names_deleter)> names(
        static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(certificate, NID_subject_alt_name, nullptr, nullptr)),
        names_deleter);
    for (int index = 0; names && index < sk_GENERAL_NAME_num(names.get()); ++index) {
        const GENERAL_NAME* name = sk_GENERAL_NAME_value(names.get(), index);
        if (name->type == GEN_URI) {
            const ASN1_IA5STRING* uri = name->d.uniformResourceIdentifier;
            info.uri_sans.emplace_back(reinterpret_cast<const char*>(ASN1_STRING_get0_data(uri)),
                                       static_cast<std::size_t>(ASN1_STRING_length(uri)));
        }
    }

    const auto usages_deleter = [](EXTENDED_KEY_USAGE* usages) { EXTENDED_KEY_USAGE_free(usages); };
    std::unique_ptr<EXTENDED_KEY_USAGE, decltype(usages_deleter)> usages(
        static_cast<EXTENDED_KEY_USAGE*>(X509_get_ext_d2i(certificate, NID_ext_key_usage, nullptr, nullptr)),
        usages_deleter);
    for (int index = 0; usages && index < sk_ASN1_OBJECT_num(usages.get()); ++index) {
        char oid[128];
        const int length = OBJ_obj2txt(oid, sizeof(oid), sk_ASN1_OBJECT_value(usages.get(), index), 1);
        if (length > 0 && static_cast<std::size_t>(length) < sizeof(oid)) {
            info.key_purpose_oids.emplace_back(oid, static_cast<std::size_t>(length));
        }
    }
    return info;
}

// The verified client certificate of a TLS session, if any.
[[nodiscard]] auto verified_peer_certificate(SSL* ssl) -> std::optional<PeerCertificate>
{
    std::unique_ptr<X509, decltype(&X509_free)> certificate(SSL_get1_peer_certificate(ssl), X509_free);
    if (!certificate || SSL_get_verify_result(ssl) != X509_V_OK) {
        return std::nullopt;
    }
    return peer_certificate_from_x509(certificate.get());
}

} // namespace

auto verified_peer_certificate_of(void* openssl_ssl) -> std::optional<PeerCertificate>
{
    return verified_peer_certificate(static_cast<SSL*>(openssl_ssl));
}

auto node_uuid_of(const PeerCertificate& certificate) -> std::optional<std::string>
{
    constexpr std::string_view prefix = "spiffe://s7/node/";
    std::optional<std::string> found;
    for (const auto& uri : certificate.uri_sans) {
        if (uri.starts_with(prefix)) {
            if (found) {
                return std::nullopt; // more than one node identity
            }
            found = uri.substr(prefix.size());
        }
    }
    return found;
}

auto check_node_identity(const std::optional<PeerCertificate>& certificate, const std::string_view claimed_node_uuid) -> NodeIdentity
{
    if (!certificate) {
        return NodeIdentity::Unverified;
    }
    const auto uuid = node_uuid_of(*certificate);
    return uuid && !claimed_node_uuid.empty() && *uuid == claimed_node_uuid ? NodeIdentity::Verified : NodeIdentity::Mismatch;
}

auto to_string(const NodeIdentity identity) -> std::string
{
    switch (identity) {
        case NodeIdentity::Verified: return "verified";
        case NodeIdentity::Unverified: return "unverified";
        case NodeIdentity::Mismatch: return "identity_mismatch";
    }
    return "unverified";
}

auto inspect_certificate_file(const std::string& pem_path) -> PeerCertificate
{
    std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new_file(pem_path.c_str(), "r"), BIO_free);
    if (!bio) {
        throw std::runtime_error("Could not open certificate: '" + pem_path + "'.");
    }
    std::unique_ptr<X509, decltype(&X509_free)> certificate(PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr), X509_free);
    if (!certificate) {
        throw std::runtime_error("Could not parse PEM certificate: '" + pem_path + "'.");
    }
    return peer_certificate_from_x509(certificate.get());
}

auto parse_ws_url(const std::string& url) -> ParsedWebSocketUrl
{
    ParsedWebSocketUrl parsed;
    std::size_t host_start = 0;
    if (url.rfind("ws://", 0) == 0) {
        parsed.secure = false;
        host_start = std::strlen("ws://");
    } else if (url.rfind("wss://", 0) == 0) {
        parsed.secure = true;
        host_start = std::strlen("wss://");
    } else {
        throw std::invalid_argument("Only ws:// and wss:// URLs are supported: '" + url + "'.");
    }
    const auto path_pos = url.find('/', host_start);
    const auto host_port = path_pos == std::string::npos ? url.substr(host_start) : url.substr(host_start, path_pos - host_start);

    const auto colon_pos = host_port.rfind(':');
    if (colon_pos == std::string::npos || colon_pos == 0 || colon_pos + 1 >= host_port.size()) {
        throw std::invalid_argument("WebSocket URL must include host:port: '" + url + "'.");
    }

    parsed.host = host_port.substr(0, colon_pos);
    if (parsed.host.starts_with('[') && parsed.host.ends_with(']')) {
        parsed.host = parsed.host.substr(1, parsed.host.size() - 2);
    } else if (parsed.host.find(':') != std::string::npos) {
        throw std::invalid_argument("IPv6 WebSocket addresses must be bracketed: '" + url + "'.");
    }
    parsed.port = host_port.substr(colon_pos + 1);
    parsed.target = path_pos == std::string::npos ? "/" : url.substr(path_pos);
    return parsed;
}

// ============================================================================
// Stream table: the streams of one endpoint and the blocking graph-side API.
// One mutex guards every StreamProducer / StreamConsumer; the transport's I/O
// thread and the graph threads both take it, and nothing else touches the
// stream objects.
// ============================================================================
namespace {

using stream::Clock;
using stream::FaultCode;

// Frame services live under the endpoint table's mutex, like scalar services.
// The fixed alias is derived from the stream UUID; collisions are rejected.
struct FrameTraceRing {
    std::array<FrameTraceEvent, 16384> events{};
    std::size_t next{}, count{};
    // Accessed only under the endpoint table mutex.
    void add(FrameTraceEvent event) {
        events[next] = event;
        next = (next + 1) % events.size();
        count = std::min(count + 1, events.size());
    }
    std::vector<FrameTraceEvent> snapshot() const {
        std::vector<FrameTraceEvent> result;
        result.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            result.push_back(events[(next + events.size() - count + i) % events.size()]);
        return result;
    }
};

// The graph publishes its position in the current packet. The endpoint folds
// that prefix into its ordinary queue and ACK ledger under the table mutex.
struct FrameReadProgress {
    static constexpr std::uint64_t stopped = UINT64_C(1) << 63;
    std::atomic<std::uint64_t> position{};
    std::size_t accounted{}; // table mutex
};

class PacketFrameReader final : public FrameReader {
public:
    using Refill = std::function<frames::Status(PacketFrameReader&, Clock::time_point)>;
    PacketFrameReader(const frames::Descriptor& d, std::shared_ptr<FrameReadProgress> progress,
                      const std::shared_ptr<frames::BufferBudget>& budget, Refill refill,
                      std::function<void()> packet_consumed = {})
        : progress_(std::move(progress)), refill_(std::move(refill)), packet_consumed_(std::move(packet_consumed)), type_(d.type),
          stride_(d.channels.size() * signal_type_info(d.type).storage_bytes) {
        visit_signal_type(type_, [&]<SignalType T>() {
            using Value = signal_storage_t<T>;
            const auto count = d.channels.size() * d.max_frames_per_packet;
            const auto bytes = count * sizeof(Value);
            budget->reserve(bytes);
            Value* values;
            try { values = new Value[count]; }
            catch (...) { budget->release(bytes); throw; }
            data_ = std::shared_ptr<void>(values, [budget, bytes](void* p) {
                delete[] static_cast<Value*>(p);
                budget->release(bytes);
            });
        });
    }

    // Called by the graph thread under the table mutex after reconciling
    // the preceding packet. No receive pool lease escapes this call.
    void load(const frames::Packet& packet) {
        wire::decode_elements(type_, packet.payload.bytes(), data_.get());
        info_ = packet.info;
        offset_ = event_ = 0;
        progress_->accounted = 0;
        progress_->position.store(0, std::memory_order_relaxed);
    }

    frames::Status read(void* values, frames::Info& info, Clock::time_point due) override {
        for (;;) {
            if (offset_ < info_.frames && (due == Clock::time_point::max() || Clock::now() < due)) {
                // A fault or close sets the high bit. Only one of that operation
                // and the next graph read can win at this frame boundary.
                std::uint64_t expected = offset_;
                if (progress_->position.compare_exchange_strong(expected, offset_ + 1, std::memory_order_relaxed))
                    break;
            }
            const auto status = refill_(*this, due);
            if (status != frames::Status::Ok) return status;
        }
        std::memcpy(values, static_cast<const std::byte*>(data_.get()) + offset_ * stride_, stride_);
        info.first_frame = info_.first_frame + offset_;
        info.segment = info_.segment;
        info.configuration_revision = info_.configuration_revision;
        info.timing_revision = info_.timing_revision;
        info.segment_start = info_.segment_start && !offset_;
        info.fault_only = false;
        info.frames = 1;
        info.event_count = 0;
        while (event_ < info_.event_count && info_.events[event_].offset == offset_) {
            auto& event = info.events[info.event_count++];
            event = info_.events[event_++];
            event.offset = 0;
        }
        ++offset_;
        if (packet_consumed_ && offset_ == info_.frames) packet_consumed_();
        return frames::Status::Ok;
    }
private:
    std::shared_ptr<FrameReadProgress> progress_;
    Refill refill_;
    std::function<void()> packet_consumed_;
    SignalType type_;
    std::size_t stride_;
    std::shared_ptr<void> data_;
    frames::Info info_;
    std::uint32_t offset_{}, event_{};
};

struct FrameStreamState {
    FrameTraceRing* trace{};
    FrameStreamConfig config;
    std::shared_ptr<frames::BufferPool> pool;
    std::unique_ptr<frames::FrameSink> sink;
    std::unique_ptr<frames::FrameSource> source;
    std::shared_ptr<frames::BufferBudget> budget;
    std::vector<std::max_align_t> pending;
    std::size_t pending_frames{}, reserved_pending{};
    Clock::time_point pending_since{};
    std::uint32_t alias{};
    std::optional<stream::ConsumerKey> ack_peer;
    std::uint64_t published{}, received{}, acked{}, initial_sequence{};
    std::shared_ptr<FrameReadProgress> reader;
    void reconcile_reader() {
        if (!reader) return;
        const auto delivered = reader->position.load(std::memory_order_relaxed) & ~FrameReadProgress::stopped;
        if (delivered > reader->accounted) {
            const auto count = delivered - reader->accounted;
            source->commit_delivered(count);
            received += count;
            reader->accounted = delivered;
        }
    }
    void stop_reader() {
        if (reader) {
            reader->position.fetch_or(FrameReadProgress::stopped, std::memory_order_relaxed);
            reconcile_reader();
        }
    }
    frames::Status fault{frames::Status::Ok};
    std::size_t buffered_at_receive_deadline{};
    bool waited_at_receive_deadline{};
    bool pending_terminal{};

    FrameStreamState(FrameStreamConfig value, StreamRole role, stream::SequenceStore& sequences,
                     std::shared_ptr<frames::BufferBudget> node_budget)
        : config(std::move(value)), budget(std::move(node_budget))
    {
        const auto& d = config.descriptor;
        d.validate();
        alias = 0x80000000u | static_cast<std::uint32_t>(crc32(0, d.stream_id.data(), d.stream_id.size()));
        pool = std::make_shared<frames::BufferPool>(d.window_packets,
            role == StreamRole::Producer ? d.max_message_bytes() : d.max_payload_bytes(), budget);
        if (role == StreamRole::Producer) {
            sink = std::make_unique<frames::FrameSink>(d, sequences, pool, alias);
            initial_sequence = sink->next_sequence();
            const auto bytes = std::size_t(d.max_frames_per_packet) * d.channels.size() * signal_type_info(d.type).storage_bytes;
            const auto slots = (bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t);
            budget->reserve(slots * sizeof(std::max_align_t));
            try { pending.resize(slots); }
            catch (...) { budget->release(slots * sizeof(std::max_align_t)); throw; }
            reserved_pending = slots * sizeof(std::max_align_t);
        } else source = std::make_unique<frames::FrameSource>(d, pool, alias);
    }
    ~FrameStreamState() { budget->release(reserved_pending); }
    bool sequence_ready() {
        try { return sink->sequence_ready(); }
        catch (const std::runtime_error&) {
            fault = frames::Status::StateLost;
            pending_terminal = false;
            return false;
        }
    }
    bool flush(Clock::time_point now, bool force = false) {
        if (pending_terminal) {
            if (!sequence_ready()) return false;
            sink->fault(frames::Status::ContinuityLost);
            pending_terminal = false;
            return true;
        }
        if (!sink || !pending_frames || fault != frames::Status::Ok) return false;
        const auto& d = config.descriptor;
        if (!force && pending_frames < d.max_frames_per_packet && now - pending_since < config.max_batch_latency) return false;
        if (!sequence_ready()) return false;
        const auto result = sink->publish_copy(pending.data(), pending_frames);
        if (result.status != frames::Status::Ok && result.status != frames::Status::Backpressure) fault = result.status;
        if (!result.frames) return false;
        const auto stride = d.channels.size() * signal_type_info(d.type).storage_bytes;
        if (trace) {
            const auto sealed = Clock::now();
            trace->add({FrameTraceEvent::Kind::Sealed, d.stream_id, published - pending_frames,
                        result.frames, sealed, sealed, {}});
        }
        pending_frames -= result.frames;
        if (pending_frames) std::memmove(pending.data(), reinterpret_cast<const std::uint8_t*>(pending.data()) + result.frames * stride, pending_frames * stride);
        return true;
    }
    frames::Status status() const {
        if (fault != frames::Status::Ok || !source) return fault;
        return source->status();
    }
    // Closing or rolling back an element must preserve the original stream fault.
    void latch(frames::Status fallback) {
        stop_reader();
        fault = status();
        if (fault == frames::Status::Ok) fault = fallback;
    }
    wire::ControlMessage resume() const {
        return {wire::ControlKind::Resume, alias, source->next_expected(), config.descriptor.stream_id};
    }
};

struct StreamEntry {
    std::unique_ptr<FrameStreamState> frame;
    StreamHandle handle;
    StreamRole role{StreamRole::Producer};
    stream::StreamConfig config;
    std::unique_ptr<stream::StreamProducer> producer;
    std::unique_ptr<stream::StreamConsumer> consumer;
    bool open{true}; // owned by an element; a closed stream keeps its state
    std::uint64_t unauthorized{}; // see StreamStatus::unauthorized
    // Producer: the peer node of each consumer identity it served, so a
    // reopen with other consumer_nodes can drop the ones no longer allowed.
    std::unordered_map<stream::ConsumerKey, std::string> consumer_peers;
    std::deque<RecentFault> recent_faults;
    FaultCode noted{FaultCode::None}; // the stream fault already in recent_faults
    Clock::time_point late_noted{};    // LATE goes to recent_faults at most once a second

    // After a packet arrived late (lock held).
    void note_late()
    {
        const auto now = Clock::now();
        if (now - late_noted < std::chrono::seconds(1)) {
            return;
        }
        late_noted = now;
        const auto latency = consumer->latency();
        note(FaultCode::Late, "latency_ms=" + std::to_string(latency.last_ns / 1'000'000) +
                                  " max_latency_ms=" + std::to_string(config.max_latency ? config.max_latency->count() : 0));
    }

    [[nodiscard]] FaultCode fault_code() const { if (!frame) return producer ? producer->fault_code() : consumer->fault_code();
        const auto status = frame->status();
        if (status == frames::Status::Ok || status == frames::Status::Closed) return FaultCode::None;
        if (status == frames::Status::Backpressure) return FaultCode::SendLogOverflow;
        if (status == frames::Status::SourceOverflow || status == frames::Status::ContinuityLost) return FaultCode::StreamStateLost;
        if (status == frames::Status::SequenceGap) return FaultCode::SequenceGap;
        if (status == frames::Status::DeadlineMissed) return FaultCode::DeadlineMissed;
        if (status == frames::Status::SinkUnderflow) return FaultCode::Underrun;
        if (status == frames::Status::StateLost) return FaultCode::StreamStateLost;
        return FaultCode::MalformedPacket; }

    void note(const FaultCode code, std::string detail)
    {
        if (recent_faults.size() == kMaxRecentFaults) {
            recent_faults.pop_front();
        }
        recent_faults.push_back(RecentFault{code, std::move(detail), std::chrono::system_clock::now()});
    }
    // Records the stream's fault once, when it is first seen.
    void note_fault()
    {
        const auto code = fault_code();
        if (code != FaultCode::None && code != noted) {
            std::string detail = frame ? frames::to_string(frame->status()) : std::string{};
            if (code == FaultCode::DeadlineMissed && frame && frame->source) {
                detail += " buffered_frames=" + std::to_string(frame->buffered_at_receive_deadline);
                detail += frame->waited_at_receive_deadline ? " waited_for_data=true" : " waited_for_data=false";
            }
            note(code, std::move(detail));
        }
        noted = code;
    }
};

std::string stream_key(const wire::StreamId& id)
{
    return std::string(reinterpret_cast<const char*>(id.data()), id.size());
}

class StreamTable {
public:
    // Called with the lock held after producer data or consumer progress changed,
    // so the transport can send (posts work; must not block).
    std::function<void(StreamEntry&)> on_producer_data;
    bool flush_local_scalar_writes{}; // local peers can consume even a single pending sample immediately
    std::function<void(StreamEntry&)> on_consumer_opened;
    // After the graph took elements (lock held): an in-memory consumer acknowledges.
    std::function<void(StreamEntry&)> on_consumed;

    const std::unique_ptr<FrameTraceRing> trace;

    explicit StreamTable(stream::SequenceStore& sequences, std::size_t frame_bytes = 64 * 1024 * 1024,
                         bool trace_frames = false)
        : trace(trace_frames ? std::make_unique<FrameTraceRing>() : nullptr), sequences_(sequences), frame_budget_(std::make_shared<frames::BufferBudget>(frame_bytes)) {}

    // Reopening a closed stream of the same type continues it (a redeployed
    // graph takes over the stream without loss); another type starts anew.
    StreamHandle open(const stream::StreamConfig& config, const StreamRole role, const FrameStreamConfig* frame_config = nullptr)
    {
        std::unique_lock lock(mutex);
        auto& index = role == StreamRole::Producer ? producers_ : consumers_;
        if (const auto it = index.find(stream_key(config.stream_id)); it != index.end()) {
            auto& existing = *entries_.at(it->second);
            if (existing.open) {
                throw std::invalid_argument("Stream " + wire::to_string(config.stream_id) + " is already open as " +
                                            (role == StreamRole::Producer ? "producer" : "consumer") + ".");
            }
            if (existing.frame || frame_config) {
                throw std::invalid_argument("Frame stream reopening requires a new stream_id and graph boundary.");
            }
            if (existing.config.type == config.type) {
                existing.open = true;
                existing.config.max_block = config.max_block;
                existing.config.max_wait = config.max_wait;
                existing.config.producer_node = config.producer_node;
                existing.config.consumer_nodes = config.consumer_nodes;
                existing.config.max_latency = config.max_latency;
                if (existing.producer && !config.consumer_nodes.empty()) {
                    // A consumer the new configuration no longer names must
                    // neither be served nor keep pinning the send log.
                    std::erase_if(existing.consumer_peers, [&](const auto& consumer) {
                        if (std::ranges::find(config.consumer_nodes, consumer.second) != config.consumer_nodes.end()) {
                            return false;
                        }
                        existing.producer->forget(consumer.first);
                        return true;
                    });
                }
                changed.notify_all();
                return existing.handle;
            }
            entries_.erase(it->second);
            index.erase(it);
        }
        auto entry = std::make_unique<StreamEntry>();
        if (next_handle_ >= 0x80000000u) throw std::overflow_error("Stream handle space exhausted");
        if (auto* other = role == StreamRole::Producer ? find_consumer(config.stream_id) : find_producer(config.stream_id)) {
            if (bool(other->frame) != bool(frame_config)) throw std::invalid_argument("Scalar/frame stream identity conflict");
            if (frame_config && other->frame->config.descriptor != frame_config->descriptor)
                throw std::invalid_argument("Frame descriptor mismatch between local endpoints");
        }
        entry->handle = StreamHandle{next_handle_++};
        entry->role = role;
        entry->config = config;
        if (frame_config) {
            entry->frame = std::make_unique<FrameStreamState>(*frame_config, role, sequences_, frame_budget_);
            entry->frame->trace = trace.get();
            for (const auto& [_, other] : entries_) {
                if (other->role == role && other->frame && other->frame->alias == entry->frame->alias)
                    throw std::invalid_argument("Frame stream alias collision; use a new stream UUID");
            }
        } else if (role == StreamRole::Producer) {
            entry->producer = std::make_unique<stream::StreamProducer>(config, sequences_);
            entry->producer->set_stamp_send_time(clock_usable_);
        } else {
            // The alias is the handle: unique among this endpoint's consumer streams.
            entry->consumer = std::make_unique<stream::StreamConsumer>(config, static_cast<std::uint32_t>(entry->handle.value));
        }
        const auto handle = entry->handle;
        index[stream_key(config.stream_id)] = handle.value;
        auto& stored = *entries_.emplace(handle.value, std::move(entry)).first->second;
        if (role == StreamRole::Consumer && on_consumer_opened) {
            on_consumer_opened(stored);
        }
        if (role == StreamRole::Producer && on_producer_data) {
            on_producer_data(stored); // apply RESUMEs that arrived before the producer opened
        }
        return handle;
    }

    StreamHandle open_frame(const FrameStreamConfig& config, StreamRole role) {
        config.descriptor.validate();
        if (config.max_batch_latency.count() < 0 || config.max_block.count() < 0 || config.max_wait.count() < 0)
            throw std::invalid_argument("Negative frame timeout");
        stream::StreamConfig route;
        route.stream_id = config.descriptor.stream_id; route.type = config.descriptor.type;
        route.producer_node = config.producer_node; route.consumer_nodes = config.consumer_nodes;
        return open(route, role, &config);
    }
    frames::PublishResult publish_frames(StreamHandle handle, const void* values, std::size_t count, bool flush_partial, Clock::time_point due) {
        const auto entered = trace ? Clock::now() : Clock::time_point{};
        std::unique_lock lock(mutex);
        const auto acquired = trace ? Clock::now() : Clock::time_point{};
        auto& entry = require(handle, StreamRole::Producer);
        if (!entry.frame) throw std::invalid_argument("Not a frame producer");
        if (discard_production.load()) return {count, frames::Status::Ok}; // no consumer can ever connect
        auto& f = *entry.frame;
        const auto stride = f.config.descriptor.channels.size() * signal_type_info(entry.config.type).storage_bytes;
        if ((count && !values) || count > SIZE_MAX / stride)
            throw std::invalid_argument("Invalid native frame input");
        if (trace) trace->add({FrameTraceEvent::Kind::Publish, entry.config.stream_id,
                               f.published, count, entered, acquired, due});
        auto now = Clock::now();
        const auto deadline = std::min(now + f.config.max_block, due);
        std::size_t done = 0;
        while (done < count) {
            if (!entry.open) return {done, frames::Status::Closed};
            if (f.fault != frames::Status::Ok) return {done, f.fault};
            if (now >= due) {
                f.latch(frames::Status::DeadlineMissed);
                return {done, f.fault};
            }
            const bool sealed_before_append = f.flush(now);
            if (f.fault != frames::Status::Ok) return {done, f.fault};
            if (f.pending_frames < f.config.descriptor.max_frames_per_packet) {
                if (!f.pending_frames) f.pending_since = now;
                const auto take = std::min(count - done, f.config.descriptor.max_frames_per_packet - f.pending_frames);
                std::memcpy(reinterpret_cast<std::uint8_t*>(f.pending.data()) + f.pending_frames * stride,
                    static_cast<const std::uint8_t*>(values) + done * stride, take * stride);
                f.pending_frames += take; done += take; f.published += take;
                const bool sealed_after_append = f.flush(now, flush_partial);
                if (f.fault != frames::Status::Ok) return {done, f.fault};
                if ((sealed_before_append || sealed_after_append) && on_producer_data) on_producer_data(entry);
                // Sealing a packet can free staging capacity synchronously.
                // Recheck it before waiting for another thread to return credit.
            } else if (changed.wait_until(lock, deadline) == std::cv_status::timeout) {
                f.latch(deadline == due ? frames::Status::DeadlineMissed : frames::Status::Backpressure);
                return {done, f.fault};
            }
            if (done < count) now = Clock::now();
        }
        return {done, frames::Status::Ok};
    }
    frames::ReceiveResult receive_frames(StreamHandle handle, void* values, std::size_t count, Clock::time_point due,
                                         const std::function<void(StreamEntry&)>& starving = {}, PacketFrameReader* reader = nullptr) {
        const auto entered = trace ? Clock::now() : Clock::time_point{};
        std::unique_lock lock(mutex);
        const auto acquired = trace ? Clock::now() : Clock::time_point{};
        auto& entry = require(handle, StreamRole::Consumer);
        if (!entry.frame) throw std::invalid_argument("Not a frame consumer");
        auto& f = *entry.frame;
        if (bool(f.reader) != bool(reader)) throw std::logic_error("Frame consumer has an exclusive reader");
        f.reconcile_reader();
        // A buffered socket receive has nothing to wait for. Start its wait
        // budget on the first empty read and retain it across wakeups. A local
        // transfer can do synchronous work, so include it in the wait budget.
        std::optional<Clock::time_point> deadline;
        bool waited_for_data = false;
        if (starving) deadline = std::min(Clock::now() + f.config.max_wait, due);
        while (true) {
            if (!entry.open) return {0, frames::Status::Closed, {}, {}};
            if (f.fault != frames::Status::Ok) return {0, f.fault, {}, {}};
            if (starving) starving(entry);
            if (due != Clock::time_point::max() && Clock::now() >= due) {
                f.buffered_at_receive_deadline = f.source->buffered_frames();
                f.waited_at_receive_deadline = waited_for_data;
                if (trace) trace->add({FrameTraceEvent::Kind::MissedReadLock, entry.config.stream_id,
                                       f.received, count, entered, acquired, due});
                f.latch(frames::Status::DeadlineMissed);
                return {0, f.fault, {}, {}};
            }
            if (reader) {
                auto packet = f.source->front_packet();
                if (packet.payload) {
                    reader->load(packet);
                    return {packet.info.frames, frames::Status::Ok, {}, {}};
                }
            }
            auto result = reader ? f.source->consume(0) : f.source->receive_copy(values, count);
            f.received += result.frames;
            if (on_consumed) on_consumed(entry);
            if (result.frames || (result.status != frames::Status::Ok && result.status != frames::Status::Backpressure) || count == 0)
                return result;
            if (!deadline) deadline = std::min(Clock::now() + f.config.max_wait, due);
            waited_for_data = true;
            const auto waiting = trace ? Clock::now() : Clock::time_point{};
            const auto wake = changed.wait_until(lock, *deadline);
            if (trace) trace->add({FrameTraceEvent::Kind::Wait, entry.config.stream_id,
                                   f.received, f.source->buffered_frames(), waiting, Clock::now(), *deadline});
            if (wake == std::cv_status::timeout) {
                if (*deadline == due) continue; // latch the block fault before consuming any late frame
                f.source->sink_underflow();
                return {0, frames::Status::SinkUnderflow, {}, {}};
            }
        }
    }
    std::unique_ptr<FrameReader> make_reader(StreamHandle handle, PacketFrameReader::Refill refill,
                                             std::function<void()> consumed = {}) {
        std::lock_guard lock(mutex);
        auto& entry = require(handle, StreamRole::Consumer);
        if (!entry.open || !entry.frame || !entry.frame->source || entry.frame->reader)
            throw std::logic_error("Expected an open frame consumer without a reader");
        auto& frame = *entry.frame;
        auto progress = std::make_shared<FrameReadProgress>();
        auto reader = std::make_unique<PacketFrameReader>(frame.config.descriptor, progress, frame.budget,
                                                          std::move(refill), std::move(consumed));
        frame.reader = std::move(progress);
        return reader;
    }

    std::size_t await_frame_batch(StreamHandle handle, Clock::time_point wake, const std::function<bool()>& interrupted) {
        std::unique_lock lock(mutex);
        auto& entry = require(handle, StreamRole::Consumer);
        if (!entry.frame || !entry.frame->source) throw std::invalid_argument("Not a frame consumer");
        auto& f = *entry.frame;
        f.reconcile_reader();
        const auto due = std::min(wake, Clock::now() + f.config.max_wait);
        while (entry.open && f.fault == frames::Status::Ok) {
            if (const auto ready = f.source->next_batch()) return std::max<std::size_t>(1, *ready);
            if (interrupted()) return 0;
            const auto now = Clock::now();
            if (now >= due) {
                if (due == wake) return 0;
                f.source->sink_underflow();
                break;
            }
            // Service stop and scheduled replacements have no stream packet.
            changed.wait_until(lock, std::min(due, now + std::chrono::milliseconds(5)));
        }
        return 1; // let the normal graph step observe the terminal
    }
    void fault_frames(StreamHandle handle) {
        std::lock_guard lock(mutex);
        if (auto* entry = find(handle); entry && entry->open && entry->frame) {
            auto& frame = *entry->frame;
            frame.latch(frames::Status::StateLost);
            if (frame.sink && frame.sink->state() == frames::SourceState::Active) {
                // Sealed packets remain replayable. The unsealed batch may contain
                // the failed graph step, and total loss beyond it is unknown.
                frame.pending_terminal = true;
                frame.flush(Clock::now());
                frame.pending_frames = 0;
                if (on_producer_data) on_producer_data(*entry);
            }
        }
        changed.notify_all();
    }
    void shutdown_frames() {
        std::lock_guard lock(mutex);
        for (auto& [_, entry] : entries_) if (entry->frame) entry->frame->latch(frames::Status::Closed);
        changed.notify_all();
    }

    void close(const StreamHandle handle)
    {
        std::unique_lock lock(mutex);
        const auto it = entries_.find(handle.value);
        if (it == entries_.end()) {
            return;
        }
        it->second->open = false;
        if (it->second->frame) {
            auto& f = *it->second->frame;
            f.latch(frames::Status::Closed);
            it->second->note_fault();
            // A released graph no longer publishes, but its peers can still
            // attach and drain the sealed prefix and the ordered terminal.
            if (f.sink && !f.pending_terminal && f.sink->state() == frames::SourceState::Active) f.sink->close();
            if (f.source) f.source->close();
        }
        changed.notify_all();
    }

    PublishResult publish(const StreamHandle handle, const void* elements, const std::size_t count,
                          const std::span<const wire::TimestampRecord> times, Clock::time_point due)
    {
        std::unique_lock lock(mutex);
        auto& entry = require(handle, StreamRole::Producer);
        if (entry.frame) throw std::invalid_argument("Use publish_frames for frame streams");
        if (discard_production.load()) return {count, FaultCode::None}; // no consumer can ever connect
        auto& producer = *entry.producer;
        const auto element_bytes = signal_type_info(entry.config.type).storage_bytes;
        const auto* bytes = static_cast<const std::uint8_t*>(elements);
        std::size_t done = 0;
        std::optional<Clock::time_point> deadline;
        while (done < count) {
            if (producer.fault_code() != FaultCode::None) {
                if (producer.fault_code() == FaultCode::DeadlineMissed) return {done, FaultCode::DeadlineMissed};
                return {count, producer.fault_code()}; // a faulted stream drops data; the graph continues
            }
            const auto now = Clock::now();
            if (due != Clock::time_point::max() && now >= due) {
                producer.fault(FaultCode::DeadlineMissed);
                return {done, FaultCode::DeadlineMissed};
            }
            auto batch = count - done;
            if (due != Clock::time_point::max() && !entry.config.explicit_timestamps())
                batch = std::min<std::size_t>(batch, entry.config.max_elements_per_packet);
            const auto sequence = producer.next_sequence();
            const auto added = producer.append(bytes + done * element_bytes, batch, now, times);
            done += added;
            if (on_producer_data && (flush_local_scalar_writes || producer.next_sequence() != sequence)) {
                on_producer_data(entry);
            }
            if (added == batch) continue;
            // Backpressure: wait for acknowledgements, up to max_block.
            if (!deadline) {
                deadline = std::min(now + entry.config.max_block, due);
            }
            const auto wait_start = Clock::now();
            const bool room = changed.wait_until(lock, *deadline, [&] {
                return !entries_.contains(handle.value) || !producer.log_full() || producer.fault_code() != FaultCode::None;
            });
            if (!entries_.contains(handle.value)) {
                return {done, FaultCode::None};
            }
            producer.add_blocked_time(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - wait_start));
            if (!room) {
                producer.fault(*deadline == due ? FaultCode::DeadlineMissed : FaultCode::SendLogOverflow);
                return {done, producer.fault_code()};
            }
        }
        return {count, FaultCode::None};
    }

    // `starving` is called (lock held) when a receive has to wait: the in-memory
    // endpoint flushes partial batches there.
    ReceiveResult receive(const StreamHandle handle, void* elements, const std::size_t count, Clock::time_point due,
                          const std::function<void(StreamEntry&)>& starving = {})
    {
        std::unique_lock lock(mutex);
        auto& entry = require(handle, StreamRole::Consumer);
        if (entry.frame) throw std::invalid_argument("Use receive_frames for frame streams");
        auto& consumer = *entry.consumer;
        const auto element_bytes = signal_type_info(entry.config.type).storage_bytes;
        auto* bytes = static_cast<std::uint8_t*>(elements);
        std::size_t taken = 0;
        const auto deadline = std::min(Clock::now() + entry.config.max_wait, due);
        std::vector<wire::TimestampRecord> first_times;
        while (true) {
            if (consumer.fault_code() == FaultCode::DeadlineMissed) break;
            if (due != Clock::time_point::max() && Clock::now() >= due) {
                consumer.fault(FaultCode::DeadlineMissed);
                break;
            }
            const auto before = taken;
            taken += consumer.take(bytes + taken * element_bytes, count - taken, taken == 0 ? &first_times : nullptr);
            if (taken > before && on_consumed) {
                on_consumed(entry);
            }
            if (taken == count || consumer.fault_code() != FaultCode::None) {
                break;
            }
            if (starving) {
                starving(entry);
                if (consumer.available()) continue; // recheck the deadline before taking the newly delivered sample
            }
            const bool data = changed.wait_until(lock, deadline, [&] {
                return !entries_.contains(handle.value) || consumer.available() > 0 || consumer.fault_code() != FaultCode::None;
            });
            if (!entries_.contains(handle.value)) {
                return {taken, FaultCode::None, std::move(first_times)};
            }
            if (!data) {
                consumer.fault(deadline == due ? FaultCode::DeadlineMissed : FaultCode::Underrun);
                break;
            }
        }
        return {taken, consumer.fault_code(), std::move(first_times)};
    }

    [[nodiscard]] std::vector<StreamStatus> statuses()
    {
        std::unique_lock lock(mutex);
        std::vector<StreamStatus> result;
        for (const auto& [_, entry] : entries_) {
            StreamStatus status;
            status.stream_id = entry->config.stream_id;
            status.role = entry->role;
            status.type = entry->config.type;
            status.unauthorized = entry->unauthorized;
            if (entry->frame) entry->frame->reconcile_reader();
            entry->note_fault();
            status.recent_faults.assign(entry->recent_faults.begin(), entry->recent_faults.end());
            if (entry->frame) {
                auto& f = *entry->frame;
                status.fault = entry->fault_code();
                status.next_sequence = f.sink ? f.sink->next_sequence() : f.source->next_expected();
                status.packets = status.next_sequence - f.initial_sequence;
                status.elements = (f.sink ? f.published : f.received) * f.config.descriptor.channels.size();
                status.send_log_depth = f.sink ? f.sink->log_depth() : 0;
                if (f.source) status.buffered_elements = f.source->buffered_frames() * f.config.descriptor.channels.size();
                status.state = !entry->open ? "closed" : status.fault != FaultCode::None ? "faulted" : "active";
            } else if (entry->producer) {
                const auto stats = entry->producer->stats();
                status.fault = entry->producer->fault_code();
                status.next_sequence = entry->producer->next_sequence();
                status.packets = stats.packets;
                status.elements = stats.elements;
                status.replayed = stats.replayed;
                status.lost_resumes = stats.lost_resumes;
                status.send_log_depth = stats.send_log_depth;
                status.blocked_total = stats.blocked_total;
                status.state = status.fault != FaultCode::None ? "faulted"
                               : !entry->open                  ? "closed"
                               : entry->producer->log_full()   ? "blocked"
                                                               : "active";
            } else {
                const auto stats = entry->consumer->stats();
                status.elements = stats.elements;
                status.fault = entry->consumer->fault_code();
                status.next_sequence = stats.next_expected;
                status.packets = stats.packets;
                status.duplicates_discarded = stats.duplicates_discarded;
                status.malformed = stats.malformed;
                status.buffered_elements = stats.buffered_elements;
                status.latency = entry->consumer->latency();
                status.state = status.fault != FaultCode::None ? "faulted" : entry->open ? "active" : "closed";
            }
            result.push_back(std::move(status));
        }
        return result;
    }

    bool recover(const wire::StreamId& id)
    {
        std::unique_lock lock(mutex);
        bool found = false;
        for (auto* index : {&producers_, &consumers_}) {
            if (const auto it = index->find(stream_key(id)); it != index->end()) {
                auto& entry = *entries_.at(it->second);
                entry.note_fault();
                // A frame fault needs a coordinated new segment/identity, never
                // the legacy restart-at-next recovery operation.
                if (entry.frame) continue;
                if (entry.producer) {
                    entry.producer->recover();
                } else {
                    entry.consumer->recover();
                }
                found = true;
            }
        }
        changed.notify_all();
        return found;
    }

    // A node serving no data: producers discard what they publish (ADR-030).
    std::atomic<bool> discard_production{false};

    void set_clock_usable(const bool usable)
    {
        std::lock_guard lock(mutex);
        clock_usable_ = usable;
        for (auto& [_, entry] : entries_) {
            if (entry->producer) {
                entry->producer->set_stamp_send_time(usable);
            }
        }
    }

    void note_all(const FaultCode code, const std::string& detail)
    {
        std::lock_guard lock(mutex);
        for (auto& [_, entry] : entries_) {
            entry->note(code, detail);
        }
    }

    // Lock held by the caller.
    StreamEntry* find(const StreamHandle handle)
    {
        const auto it = entries_.find(handle.value);
        return it == entries_.end() ? nullptr : it->second.get();
    }
    StreamEntry* find_producer(const wire::StreamId& id)
    {
        const auto it = producers_.find(stream_key(id));
        return it == producers_.end() ? nullptr : entries_.at(it->second).get();
    }
    StreamEntry* find_consumer(const wire::StreamId& id)
    {
        const auto it = consumers_.find(stream_key(id));
        return it == consumers_.end() ? nullptr : entries_.at(it->second).get();
    }
    StreamEntry* find_consumer_by_alias(const std::uint32_t alias)
    {
        if (alias & 0x80000000u) {
            for (const auto& [_, entry] : entries_)
                if (entry->role == StreamRole::Consumer && entry->frame && entry->frame->alias == alias) return entry.get();
            return nullptr;
        }
        auto* entry = find(StreamHandle{alias});
        return entry && !entry->frame && entry->role == StreamRole::Consumer ? entry : nullptr;
    }
    template <typename F>
    void for_each(F&& f)
    {
        for (auto& [_, entry] : entries_) {
            f(*entry);
        }
    }

    mutable detail::StreamTableMutex mutex;
    detail::StreamTableCondition changed;

private:
    StreamEntry& require(const StreamHandle handle, const StreamRole role)
    {
        const auto it = entries_.find(handle.value);
        if (it == entries_.end() || it->second->role != role) {
            throw std::invalid_argument(std::string("Not an open ") + (role == StreamRole::Producer ? "producer" : "consumer") + " stream.");
        }
        return *it->second;
    }

    stream::SequenceStore& sequences_;
    std::shared_ptr<frames::BufferBudget> frame_budget_;
    bool clock_usable_{true};
    std::uint64_t next_handle_{1};
    std::unordered_map<std::uint64_t, std::unique_ptr<StreamEntry>> entries_;
    std::unordered_map<std::string, std::uint64_t> producers_;
    std::unordered_map<std::string, std::uint64_t> consumers_;
};

} // namespace

// ============================================================================
// In-memory endpoint: producer and consumer of a stream in one process.
// ============================================================================

struct InMemoryRuntimeNetEndpoint::Impl {
    stream::MemorySequenceStore sequences;
    StreamTable table{sequences};

    // Lock held. Moves everything the producer has to the local consumer.
    void transfer(const wire::StreamId& id)
    {
        auto* producer = table.find_producer(id);
        auto* consumer = table.find_consumer(id);
        if (!producer || !consumer) {
            return;
        }
        if (producer->frame || consumer->frame) {
            if (!producer->frame || !consumer->frame || producer->frame->config.descriptor != consumer->frame->config.descriptor)
                throw std::invalid_argument("Frame descriptor mismatch between local endpoints");
            auto& tx = *producer->frame; auto& rx = *consumer->frame;
            if (!attached.contains(stream_key(id))) {
                tx.sink->resume("local", rx.source->next_expected());
                attached.insert(stream_key(id));
            }
            while (auto message = tx.sink->next_message("local")) rx.source->on_message(message.bytes());
            tx.sink->acknowledge("local", rx.source->consumed_up_to());
            table.changed.notify_all();
            return;
        }
        static const std::string key = "local";
        const auto now = Clock::now();
        if (!attached.contains(stream_key(id))) {
            const auto resume = consumer->consumer->resume_message();
            producer->producer->resume(key, resume.stream_alias, resume.next_expected);
            attached.insert(stream_key(id));
        }
        while (auto message = producer->producer->next_message(key)) {
            if (consumer->consumer->on_packet(wire::decode_data_packet(*message), now)) {
                consumer->note_late();
            }
        }
        // The local consumer acknowledges whatever the graph has taken.
        if (const auto ack = consumer->consumer->ack_now(now)) {
            producer->producer->acknowledge(key, ack->next_expected);
        }
        table.changed.notify_all();
    }

    void acknowledge_frame(StreamEntry& entry) {
        auto& rx = *entry.frame;
        const auto next = rx.source->consumed_up_to();
        if (next == rx.acked) return;
        if (auto* producer = table.find_producer(entry.config.stream_id)) {
            producer->frame->sink->acknowledge("local", next);
            rx.acked = next;
            if (producer->frame->flush(Clock::now(), true)) transfer(entry.config.stream_id);
            table.changed.notify_all();
        }
    }
    std::unordered_set<std::string> attached;
};

InMemoryRuntimeNetEndpoint::InMemoryRuntimeNetEndpoint() : impl_(std::make_shared<Impl>())
{
    auto* impl = impl_.get();
    impl->table.flush_local_scalar_writes = true;
    impl->table.on_producer_data = [impl](StreamEntry& entry) {
        // Within one process there is nothing to batch for: seal at once.
        if (entry.producer) entry.producer->flush(Clock::now(), true);
        impl->transfer(entry.config.stream_id);
    };
    impl->table.on_consumer_opened = [impl](StreamEntry& entry) { impl->transfer(entry.config.stream_id); };
    impl->table.on_consumed = [impl](StreamEntry& entry) {
        if (entry.frame) impl->acknowledge_frame(entry);
        else impl->transfer(entry.config.stream_id);
    };
}

InMemoryRuntimeNetEndpoint::~InMemoryRuntimeNetEndpoint() { impl_->table.shutdown_frames(); }

auto InMemoryRuntimeNetEndpoint::backend_name() const -> std::string
{
    return "inmemory";
}

auto InMemoryRuntimeNetEndpoint::open_producer(const stream::StreamConfig& config) -> StreamHandle
{
    return impl_->table.open(config, StreamRole::Producer);
}

auto InMemoryRuntimeNetEndpoint::open_consumer(const stream::StreamConfig& config) -> StreamHandle
{
    return impl_->table.open(config, StreamRole::Consumer);
}

auto InMemoryRuntimeNetEndpoint::open_frame_producer(const FrameStreamConfig& config) -> StreamHandle { return impl_->table.open_frame(config, StreamRole::Producer); }
auto InMemoryRuntimeNetEndpoint::open_frame_consumer(const FrameStreamConfig& config) -> StreamHandle { return impl_->table.open_frame(config, StreamRole::Consumer); }
auto InMemoryRuntimeNetEndpoint::publish_frames(StreamHandle handle, const void* values, std::size_t count, Clock::time_point due) -> frames::PublishResult { return impl_->table.publish_frames(handle, values, count, true, due); }
auto InMemoryRuntimeNetEndpoint::receive_frames(StreamHandle handle, void* values, std::size_t count, Clock::time_point due) -> frames::ReceiveResult {
    return impl_->table.receive_frames(handle, values, count, due);
}
std::unique_ptr<FrameReader> InMemoryRuntimeNetEndpoint::make_frame_reader(StreamHandle handle) {
    return impl_->table.make_reader(handle, [impl = impl_, handle](PacketFrameReader& reader, Clock::time_point due) {
        return impl->table.receive_frames(handle, nullptr, 1, due, {}, &reader).status;
    }, [impl = impl_, handle] {
        std::lock_guard lock(impl->table.mutex);
        auto& entry = *impl->table.find(handle);
        entry.frame->reconcile_reader();
        impl->acknowledge_frame(entry);
    });
}
std::size_t InMemoryRuntimeNetEndpoint::await_frame_batch(StreamHandle handle, Clock::time_point wake, const std::function<bool()>& interrupted) {
    return impl_->table.await_frame_batch(handle, wake, interrupted);
}
void InMemoryRuntimeNetEndpoint::fault_frames(StreamHandle handle) { impl_->table.fault_frames(handle); }

void InMemoryRuntimeNetEndpoint::close_stream(const StreamHandle handle)
{
    impl_->table.close(handle);
}

auto InMemoryRuntimeNetEndpoint::publish(const StreamHandle handle, const void* elements, const std::size_t count,
                                   const std::span<const wire::TimestampRecord> times, Clock::time_point due) -> PublishResult
{
    return impl_->table.publish(handle, elements, count, times, due);
}

auto InMemoryRuntimeNetEndpoint::receive(const StreamHandle handle, void* elements, const std::size_t count, Clock::time_point due) -> ReceiveResult
{
    auto* impl = impl_.get();
    return impl->table.receive(handle, elements, count, due, [impl](StreamEntry& entry) {
        // A waiting consumer: flush the producer's partial batch now and acknowledge.
        if (auto* producer = impl->table.find_producer(entry.config.stream_id); producer && producer->producer) {
            producer->producer->flush(Clock::now(), true);
        }
        impl->transfer(entry.config.stream_id);
    });
}

auto InMemoryRuntimeNetEndpoint::stream_statuses() const -> std::vector<StreamStatus>
{
    return impl_->table.statuses();
}

void InMemoryRuntimeNetEndpoint::set_clock_usable(const bool usable)
{
    impl_->table.set_clock_usable(usable);
}

void InMemoryRuntimeNetEndpoint::set_discard_production(const bool discard)
{
    impl_->table.discard_production = discard;
}

void InMemoryRuntimeNetEndpoint::note_on_all_streams(const stream::FaultCode code, const std::string& detail)
{
    impl_->table.note_all(code, detail);
}

auto InMemoryRuntimeNetEndpoint::recover_stream(const wire::StreamId& stream_id) -> bool
{
    return impl_->table.recover(stream_id);
}

// ============================================================================
// WebSocket endpoint: one I/O thread runs every socket operation
// asynchronously; control requests run on a separate worker thread.
// ============================================================================

namespace {

using Tcp = boost::asio::ip::tcp;
namespace websocket = boost::beast::websocket;
namespace http = boost::beast::http;
namespace ssl = boost::asio::ssl;
using PlainWs = websocket::stream<boost::beast::tcp_stream>;
using TlsWs = websocket::stream<boost::beast::ssl_stream<boost::beast::tcp_stream>>;
using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kMaxQueuedWrites = 64; // per connection, before the producer waits for write completions
constexpr auto kTick = std::chrono::milliseconds(1);
constexpr auto kReconnectDelay = std::chrono::seconds(1);
constexpr auto kAcceptRetryDelay = std::chrono::milliseconds(100);
// RESUMEs for streams not (yet) produced here, kept per connection.
constexpr std::size_t kMaxPendingResumes = 1024;
constexpr const char* kNodeHeader = "S7-Node"; // the sender's node UUID, in both handshake directions

// Data and control messages are small and already batched by the stream protocol
// (max_elements_per_packet, max_batch_latency). Nagle's algorithm would hold each small
// segment until the previous one is acknowledged, which the peer delays (up to ~40 ms on
// Linux), so it is turned off on every connection. A failure only loses that optimization.
void set_no_delay(Tcp::socket& socket)
{
    boost::system::error_code ignored;
    socket.set_option(boost::asio::ip::tcp::no_delay(true), ignored);
}

} // namespace

struct BeastRuntimeNetEndpoint::Impl : std::enable_shared_from_this<BeastRuntimeNetEndpoint::Impl> {
    struct Connection;
    using ConnectionPtr = std::shared_ptr<Connection>;
    struct Link;

    // A WebSocket connection (plain or TLS). Every member is used on the I/O
    // thread only.
    struct Connection : std::enable_shared_from_this<Connection> {
        Impl& impl;
        bool is_data{false};
        bool outbound{false};
        std::shared_ptr<Link> link; // outbound: the link it belongs to
        ControlPeer peer;
        stream::ConsumerKey consumer_key{"anonymous"};
        // The peer's node: from its verified certificate over TLS; over plain
        // WebSocket as it claims (S7-Node header) or as configured (data peer).
        std::string peer_node;
        std::string claimed_node; // S7-Node header received in the handshake
        // Consumer side: aliases of the local consumer streams RESUMEd here;
        // packets for any other alias are refused.
        std::unordered_set<std::uint32_t> resumed;
        std::unique_ptr<PlainWs> plain;
        std::unique_ptr<TlsWs> tls;
        boost::beast::flat_buffer read_buffer;
        std::deque<detail::SocketWrite> writes;
        bool writing{false};
        bool closed{false};
        std::atomic<bool> cancelled{false};
        bool control_busy{false};
        std::size_t queued_control_bytes{};
        // Producer side: streams this peer consumes, alias (theirs) -> local handle.
        std::unordered_map<std::uint32_t, std::uint64_t> producing;
        std::unordered_map<std::uint64_t, std::uint32_t> producing_alias;
        // RESUMEs for streams not (yet) produced here.
        std::unordered_map<std::string, wire::ControlMessage> pending_resumes;
        // Outbound control: the response to the request in flight.
        std::shared_ptr<std::promise<std::string>> pending_response;

        explicit Connection(Impl& owner) : impl(owner) {}

        template <typename F>
        void with_ws(F&& f)
        {
            if (tls) {
                f(*tls);
            } else {
                f(*plain);
            }
        }

        // Beast applies no WebSocket handshake timeout by default, and the
        // TCP timer is disabled for the WebSocket layer; bound the handshake
        // here. start() later installs the running-connection timeouts.
        void bound_handshake()
        {
            websocket::stream_base::timeout timeout{};
            timeout.handshake_timeout = impl.limits.handshake_timeout;
            timeout.idle_timeout = websocket::stream_base::none();
            timeout.keep_alive_pings = false;
            with_ws([&timeout](auto& ws) { ws.set_option(timeout); });
        }

        // Announces this node in the handshake (request or response).
        void decorate()
        {
            if (impl.node_uuid.empty()) {
                return;
            }
            with_ws([uuid = impl.node_uuid](auto& ws) {
                ws.set_option(websocket::stream_base::decorator([uuid](auto& message) { message.set(kNodeHeader, uuid); }));
            });
        }

        void start()
        {
            with_ws([this](auto& ws) {
                ws.set_option(websocket::stream_base::timeout::suggested(boost::beast::role_type::server));
                ws.read_message_max(is_data ? wire::kMaxPayloadBytes + 4096 : kMaxControlMessageBytes);
            });
            read();
        }

        void read()
        {
            with_ws([self = shared_from_this()](auto& ws) {
                ws.async_read(self->read_buffer, [self](const boost::system::error_code& ec, std::size_t) {
                    self->on_read(ec);
                });
            });
        }

        void on_read(const boost::system::error_code& ec)
        {
            if (ec) {
                close();
                return;
            }
            const auto data = read_buffer.cdata();
            const std::span<const std::uint8_t> message(static_cast<const std::uint8_t*>(data.data()), data.size());
            ++impl.messages_received;
            if (is_data) {
                impl.on_data_message(*this, message);
            } else {
                impl.on_control_message(*this, std::string(reinterpret_cast<const char*>(message.data()), message.size()));
            }
            read_buffer.consume(read_buffer.size());
            if (!closed) {
                read();
            }
        }

        void send(std::shared_ptr<const Bytes> bytes, const bool binary, std::optional<FrameTraceEvent> trace = {})
        {
            if (closed) {
                return;
            }
            if (!is_data && (bytes->size() > kMaxControlMessageBytes || writes.size() >= kMaxQueuedWrites ||
                             bytes->size() > impl.limits.max_pending_control_bytes - impl.pending_control_write_bytes)) {
                impl.record_error("control message of " + std::to_string(bytes->size()) +
                                  " bytes exceeds the control size or backlog limit; connection closed");
                close();
                return;
            }
            if (!is_data) {
                queued_control_bytes += bytes->size();
                impl.pending_control_write_bytes += bytes->size();
            }
            writes.push_back({std::move(bytes), binary, 0, std::move(trace)});
            if (!writing) {
                write_next();
            }
        }

        void write_next()
        {
            if (writes.empty() || closed) {
                writing = false;
                return;
            }
            writing = true;
            auto& front = writes.front();
            if (front.trace) front.trace->start = Clock::now();
            const auto bytes = front.bytes;
            const bool binary = front.binary;
            with_ws([self = shared_from_this(), bytes, binary](auto& ws) {
                ws.binary(binary);
                ws.async_write(boost::asio::buffer(*bytes), [self, bytes](const boost::system::error_code& ec, std::size_t) {
                    if (ec || self->closed) {
                        self->close();
                        return;
                    }
                    if (!self->is_data) {
                        self->queued_control_bytes -= bytes->size();
                        self->impl.pending_control_write_bytes -= bytes->size();
                    }
                    if (auto& trace = self->writes.front().trace) {
                        trace->kind = FrameTraceEvent::Kind::WriteCompleted;
                        trace->end = Clock::now();
                        std::lock_guard lock(self->impl.table.mutex);
                        self->impl.table.trace->add(*trace);
                    }
                    ++self->impl.messages_sent;
                    self->writes.pop_front();
                    self->write_next();
                    if (self->is_data && self->writes.size() < kMaxQueuedWrites / 2) {
                        self->impl.pump_connection(*self);
                    }
                });
            });
        }

        void close()
        {
            if (closed) {
                return;
            }
            closed = true;
            cancelled.store(true);
            impl.pending_control_write_bytes -= queued_control_bytes;
            queued_control_bytes = 0;
            boost::system::error_code ignored;
            if (tls) {
                boost::beast::get_lowest_layer(*tls).socket().close(ignored);
            } else if (plain) {
                boost::beast::get_lowest_layer(*plain).socket().close(ignored);
            }
            if (pending_response) {
                pending_response->set_exception(std::make_exception_ptr(std::runtime_error("control connection closed")));
                pending_response.reset();
            }
            impl.on_connection_closed(shared_from_this());
        }
    };

    explicit Impl(TransportLimits limits, std::string state_dir)
        : limits(limits)
        , sequences(state_dir.empty() ? std::unique_ptr<stream::SequenceStore>(std::make_unique<stream::MemorySequenceStore>())
                                      : std::unique_ptr<stream::SequenceStore>(
                                            std::make_unique<stream::FileSequenceStore>(std::filesystem::path(state_dir) / "streams")))
        , table(*sequences, limits.frame_buffer_bytes, limits.trace_frames)
    {
    }

    void start()
    {
        auto weak = weak_from_this();
        table.on_producer_data = [weak](StreamEntry&) {
            if (const auto self = weak.lock()) {
                self->schedule_pump();
            }
        };
        table.on_consumer_opened = [weak](StreamEntry& entry) {
            if (const auto self = weak.lock()) {
                const auto resume = entry.frame ? entry.frame->resume() : entry.consumer->resume_message();
                boost::asio::post(self->io, [self, resume, producer_node = entry.config.producer_node] {
                    for (const auto& connection : self->connections) {
                        if (connection->is_data && !connection->closed && may_produce(*connection, producer_node)) {
                            connection->resumed.insert(resume.stream_alias);
                            connection->send(std::make_shared<const Bytes>(to_bytes(resume)), true);
                        }
                    }
                });
            }
        };
        io_thread = std::thread([self = shared_from_this()] { self->io.run(); });
        schedule_tick();
    }

    void stop()
    {
        run_on_io([self = shared_from_this()] {
            self->stopping = true;
            boost::system::error_code ignored;
            for (const auto& listener : self->listeners) {
                if (listener) listener->acceptor.close(ignored);
            }
            self->tick_timer.cancel();
            for (const auto& connection : std::vector<ConnectionPtr>(self->connections.begin(), self->connections.end())) {
                connection->close();
            }
        });
        // Keep I/O alive while queued handlers drain and release their budgets.
        // A handler may itself need run_on_io(), and posts its final reply here.
        control_pool.join();
        run_on_io([this] { work.reset(); });
        if (io_thread.joinable()) io_thread.join();
        table.shutdown_frames();
        table.changed.notify_all();
    }

    [[nodiscard]] static Bytes to_bytes(const wire::ControlMessage& message)
    {
        const auto bytes = wire::encode_control_message(message);
        return Bytes(bytes.begin(), bytes.end());
    }

    // Whether the connection's peer may produce a stream configured with
    // producer_node / consume a stream with this configuration.
    [[nodiscard]] static bool may_produce(const Connection& connection, const std::string& producer_node)
    {
        return producer_node.empty() || connection.peer_node == producer_node;
    }
    [[nodiscard]] static bool may_consume(const Connection& connection, const stream::StreamConfig& config)
    {
        return config.consumer_nodes.empty() || std::ranges::find(config.consumer_nodes, connection.peer_node) != config.consumer_nodes.end();
    }

    [[nodiscard]] static std::string describe_peer(const Connection& connection)
    {
        return connection.peer_node.empty() ? std::string("an unidentified peer") : "node " + connection.peer_node;
    }

    void record_error(std::string error)
    {
        std::lock_guard lock(errors_mutex);
        if (errors.size() == 32) {
            errors.pop_front();
        }
        errors.push_back(std::move(error));
    }

    // ---- data path (I/O thread) -------------------------------------------

    void on_data_message(Connection& connection, const std::span<const std::uint8_t> message)
    {
        try {
            if (wire::is_control_message(message)) {
                on_stream_control(connection, wire::decode_control_message(message));
            } else {
                if (message.size() >= wire::kDataHeaderBytes && (message[7] & 0x80)) {
                    const auto alias = std::uint32_t(message[4]) | std::uint32_t(message[5]) << 8 |
                        std::uint32_t(message[6]) << 16 | std::uint32_t(message[7]) << 24;
                    std::unique_lock lock(table.mutex);
                    if (auto* entry = table.find_consumer_by_alias(alias); entry && entry->frame) {
                        if (!connection.resumed.contains(alias)) {
                            ++entry->unauthorized;
                            throw wire::FormatError("Frame packet from an unauthorized producer");
                        }
                        auto& frame = *entry->frame;
                        frame.reconcile_reader();
                        const auto first = table.trace ? frame.received + frame.source->buffered_frames() : 0;
                        // A frame stream keeps its entry until endpoint destruction.
                        // This I/O thread owns admission; FrameSource serializes
                        // decode with reads and close independently of other streams.
                        lock.unlock();
                        std::uint32_t admitted_frames{};
                        const bool accepted = frame.source->on_message(message, &admitted_frames);
                        lock.lock();
                        if (!accepted && frame.source->status() != frames::Status::Ok) frame.stop_reader();
                        if (table.trace && admitted_frames) {
                            const auto admitted = Clock::now();
                            table.trace->add({FrameTraceEvent::Kind::Admitted, entry->config.stream_id,
                                              first, admitted_frames, admitted, admitted, {}});
                        }
                        if (accepted && (frame.ack_peer != connection.consumer_key || consumer_sources[entry->handle.value].expired())) {
                            frame.ack_peer = connection.consumer_key;
                            consumer_sources[entry->handle.value] = connection.weak_from_this();
                        }
                        table.changed.notify_all();
                    } else if (!entry) {
                        ++unknown_stream_packets; // wire protocol section 7: an unknown alias is rejected
                    }
                } else on_data_packet(connection, wire::decode_data_packet(message));
            }
        } catch (const wire::FormatError& ex) {
            ++malformed_messages;
            record_error(std::string("malformed message from peer: ") + ex.what());
            connection.close(); // the peer reconnects and resumes
        }
    }

    void on_stream_control(Connection& connection, const wire::ControlMessage& message)
    {
        std::unique_lock lock(table.mutex);
        if (message.kind == wire::ControlKind::Ack) {
            const auto it = connection.producing.find(message.stream_alias);
            if (it != connection.producing.end()) {
                if (auto* entry = table.find(StreamHandle{it->second})) {
                    if (entry->frame) entry->frame->sink->acknowledge(connection.consumer_key, message.next_expected);
                    else entry->producer->acknowledge(connection.consumer_key, message.next_expected);
                    table.changed.notify_all();
                }
            }
        } else {
            const auto next = message.kind == wire::ControlKind::ResumeNoState ? 0 : message.next_expected;
            auto* entry = table.find_producer(message.stream_id);
            if (!entry) {
                // Not produced here (yet): remember it in case the producer opens later.
                const auto key = stream_key(message.stream_id);
                if (!connection.pending_resumes.contains(key) && connection.pending_resumes.size() >= kMaxPendingResumes) {
                    record_error("refused RESUME of unknown stream " + wire::to_string(message.stream_id) + " from " +
                                 describe_peer(connection) + ": too many pending RESUMEs");
                    return;
                }
                auto pending = message;
                pending.next_expected = next;
                connection.pending_resumes[key] = pending;
                return;
            }
            if (!attach(connection, *entry, message.stream_alias, next)) {
                return;
            }
        }
        lock.unlock();
        pump_connection(connection);
    }

    // Lock held. A consumer receives a stream through one connection: when
    // its RESUME arrives on another connection (two connections between the
    // same nodes, or a reconnect before the old connection noticed it was
    // gone), the latest RESUME wins, so packets are never sent on two
    // connections at once and cannot overtake each other.
    // A peer that is not a configured consumer is refused (false).
    bool attach(Connection& connection, StreamEntry& entry, const std::uint32_t alias, const std::uint64_t next)
    {
        if (!may_consume(connection, entry.config)) {
            ++entry.unauthorized;
            entry.note(FaultCode::UnauthorizedConsumer, describe_peer(connection));
            record_error("refused RESUME of stream " + wire::to_string(entry.config.stream_id) + " from " + describe_peer(connection) +
                         ": not a configured consumer");
            return false;
        }
        auto& route = routes[{entry.handle.value, connection.consumer_key}];
        if (const auto previous = route.lock(); previous && previous.get() != &connection) {
            if (const auto it = previous->producing_alias.find(entry.handle.value); it != previous->producing_alias.end()) {
                previous->producing.erase(it->second);
                previous->producing_alias.erase(it);
            }
        }
        route = connection.weak_from_this();
        if (entry.frame) {
            if (alias != entry.frame->alias) throw wire::FormatError("Frame alias does not match stream identity");
            try { entry.frame->sink->resume(connection.consumer_key, next); }
            catch (const std::exception& ex) { throw wire::FormatError(ex.what()); }
        } else {
            entry.producer->resume(connection.consumer_key, alias, next);
            entry.consumer_peers[connection.consumer_key] = connection.peer_node;
        }
        connection.producing[alias] = entry.handle.value;
        connection.producing_alias[entry.handle.value] = alias;
        table.changed.notify_all();
        return true;
    }

    void on_data_packet(Connection& connection, const wire::DataPacket& packet)
    {
        std::unique_lock lock(table.mutex);
        auto* entry = table.find_consumer_by_alias(packet.stream_alias);
        if (!entry) {
            ++unknown_stream_packets; // never consumed here, or replaced meanwhile; rejected (wire section 7)
            return;
        }
        if (!connection.resumed.contains(packet.stream_alias)) {
            // Not RESUMEd here: this peer is not the stream's producer.
            ++entry->unauthorized;
            entry->note(FaultCode::UnauthorizedProducer, describe_peer(connection));
            const auto id = entry->config.stream_id;
            lock.unlock();
            record_error("refused packets of stream " + wire::to_string(id) + " from " + describe_peer(connection) +
                         ": not the configured producer");
            connection.close();
            return;
        }
        if (entry->consumer->on_packet(packet, Clock::now())) {
            entry->note_late();
        }
        consumer_sources[entry->handle.value] = connection.weak_from_this();
        table.changed.notify_all();
    }

    // Called when producer data is ready to send. At most one pump waits in the
    // I/O queue: a graph stepping faster than the I/O thread runs handlers would
    // otherwise queue one per element, and write completions, ACKs and batch
    // flushes would wait behind them. The flag is cleared before the pump reads
    // the streams, so data published after that schedules the next pump.
    void schedule_pump()
    {
        if (pump_scheduled.exchange(true)) {
            return;
        }
        boost::asio::post(io, [weak = weak_from_this()] {
            if (const auto self = weak.lock()) {
                self->pump_scheduled.store(false);
                for (const auto& connection : self->connections) {
                    if (connection->is_data && !connection->closed) {
                        self->apply_pending_resumes(*connection);
                        self->pump_connection(*connection);
                    }
                }
            }
        });
    }

    void apply_pending_resumes(Connection& connection)
    {
        if (connection.pending_resumes.empty()) {
            return;
        }
        std::lock_guard lock(table.mutex);
        for (auto it = connection.pending_resumes.begin(); it != connection.pending_resumes.end();) {
            if (auto* entry = table.find_producer(it->second.stream_id)) {
                static_cast<void>(attach(connection, *entry, it->second.stream_alias, it->second.next_expected));
                it = connection.pending_resumes.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Sends the producer streams' next packets to this connection, bounded by
    // the write queue (the rest follows on write completion).
    void pump_connection(Connection& connection)
    {
        if (connection.closed || !connection.is_data) {
            return;
        }
        bool progress = true;
        constexpr auto data_limit = kMaxQueuedWrites - 1; // leave room for consumption credit
        while (progress && connection.writes.size() < data_limit) {
            progress = false;
            for (const auto& [handle, alias] : connection.producing_alias) {
                if (connection.writes.size() >= data_limit) break;
                frames::BufferPool::Lease frame_message;
                std::optional<Bytes> scalar_message;
                std::optional<FrameTraceEvent> trace;
                {
                    std::lock_guard lock(table.mutex);
                    auto* entry = table.find(StreamHandle{handle});
                    if (!entry) continue;
                    if (entry->frame) {
                        frames::FrameSink::SendPosition position;
                        frame_message = entry->frame->sink->next_message(connection.consumer_key, table.trace ? &position : nullptr);
                        if (frame_message && table.trace) {
                            const auto now = Clock::now();
                            trace = FrameTraceEvent{FrameTraceEvent::Kind::QueuedForWrite, entry->config.stream_id,
                                position.first_frame, position.frames, now, now, {}, connection.writes.size() + 1, position.replay_packets};
                            table.trace->add(*trace);
                        }
                    } else scalar_message = entry->producer->next_message(connection.consumer_key);
                }
                if (frame_message) {
                    const auto bytes = frame_message.bytes();
                    connection.send(std::make_shared<const Bytes>(bytes.begin(), bytes.end()), true, std::move(trace));
                } else if (scalar_message) {
                    connection.send(std::make_shared<const Bytes>(std::move(*scalar_message)), true);
                } else continue;
                progress = true;
            }
        }
    }

    void schedule_tick()
    {
        tick_timer.expires_after(kTick);
        tick_timer.async_wait([weak = weak_from_this()](const boost::system::error_code& ec) {
            const auto self = weak.lock();
            if (ec || !self || self->stopping) {
                return;
            }
            self->on_tick();
            self->schedule_tick();
        });
    }

    // Flushes due batches and sends due acknowledgements.
    void on_tick()
    {
        const auto now = Clock::now();
        bool flushed = false;
        std::vector<ConnectionPtr> idle_writers;
        {
            std::lock_guard lock(table.mutex);
            table.for_each([&](StreamEntry& entry) {
                if (entry.frame) {
                    auto& f = *entry.frame;
                    f.reconcile_reader();
                    if (f.sink) {
                        const auto before = f.fault;
                        flushed |= f.flush(now);
                        if (f.fault != before) table.changed.notify_all();
                        return;
                    }
                } else if (entry.producer) {
                    flushed |= entry.producer->flush(now);
                    return;
                }

                const auto route = consumer_sources.find(entry.handle.value);
                if (route == consumer_sources.end()) return;
                auto connection = route->second.lock();
                if (!connection || connection->closed) return;
                const auto alias = entry.frame ? entry.frame->alias : entry.consumer->alias();
                const auto consumed = entry.frame ? entry.frame->source->consumed_up_to() : 0;
                if (entry.frame && consumed == entry.frame->acked) return;
                const bool idle = connection->writes.empty();
                const bool queued = detail::queue_consumption_ack(connection->writes, kMaxQueuedWrites, alias,
                    [&]() -> std::optional<wire::ControlMessage> {
                        if (!entry.frame) return entry.consumer->ack_due(now);
                        auto& f = *entry.frame;
                        f.acked = consumed;
                        return wire::ControlMessage{wire::ControlKind::Ack, alias, f.acked, {}};
                    });
                if (queued && idle) idle_writers.push_back(connection);
            });
            if (flushed) {
                table.changed.notify_all();
            }
        }
        for (const auto& connection : idle_writers) connection->write_next();
        if (flushed) {
            for (const auto& connection : connections) {
                pump_connection(*connection);
            }
        }
    }

    // A new data connection: resume every local consumer stream on it.
    void on_data_connection(Connection& connection)
    {
        std::vector<Bytes> resumes;
        {
            std::lock_guard lock(table.mutex);
            table.for_each([&](StreamEntry& entry) {
                if (entry.role == StreamRole::Consumer && may_produce(connection, entry.config.producer_node)) {
                    const auto resume = entry.frame ? entry.frame->resume() : entry.consumer->resume_message();
                    if (entry.frame && entry.frame->ack_peer == connection.consumer_key) {
                        // RESUME may request no replay at all. Route consumption
                        // credit here before waiting for the next data packet.
                        consumer_sources[entry.handle.value] = connection.weak_from_this();
                        entry.frame->acked = UINT64_MAX;
                    }
                    connection.resumed.insert(resume.stream_alias);
                    resumes.push_back(to_bytes(resume));
                }
            });
        }
        for (auto& bytes : resumes) {
            connection.send(std::make_shared<const Bytes>(std::move(bytes)), true);
        }
    }

    void on_connection_closed(const ConnectionPtr& connection)
    {
        {
            std::lock_guard lock(table.mutex);
            for (const auto& [handle, _] : connection->producing_alias) {
                const auto route = routes.find({handle, connection->consumer_key});
                if (route != routes.end() && route->second.lock() == connection) {
                    routes.erase(route);
                    if (auto* entry = table.find(StreamHandle{handle})) {
                        if (entry->frame) entry->frame->sink->detach(connection->consumer_key);
                        else entry->producer->detach(connection->consumer_key);
                    }
                }
            }
        }
        connections.erase(connection);
        // A dropped connection of the current client configuration reconnects;
        // connections replaced by configure_client() do not.
        if (connection->outbound && connection->link && current(connection->link)) {
            schedule_reconnect(connection->link);
        }
    }

    // ---- control path -------------------------------------------------------

    void on_control_message(Connection& connection, std::string text)
    {
        if (connection.outbound) {
            if (auto pending = std::exchange(connection.pending_response, nullptr)) {
                pending->set_value(std::move(text));
            }
            return;
        }
        if (connection.control_busy || pending_control_requests >= limits.max_pending_control_requests ||
            text.size() > limits.max_pending_control_bytes - pending_control_bytes) {
            connection.close();
            return;
        }
        connection.control_busy = true;
        ++pending_control_requests;
        pending_control_bytes += text.size();
        ControlRequestHandler handler;
        {
            std::lock_guard lock(handler_mutex);
            handler = control_handler;
        }
        boost::asio::post(control_pool, [self = shared_from_this(), connection = connection.shared_from_this(), handler,
                                         text = std::move(text)] {
            const auto request_bytes = text.size();
            std::string response;
            try {
                if (!connection->cancelled.load()) {
                    response = handler ? handler(connection->peer, text)
                                       : R"({"type":"ERROR","protocol_version":1,"code":"INTERNAL_ERROR","message":"No control handler registered"})";
                }
            } catch (...) {
                response = R"({"type":"ERROR","protocol_version":1,"code":"INTERNAL_ERROR","message":"Control handler failed"})";
            }
            boost::asio::post(self->io, [self, connection, request_bytes, response = std::move(response)] {
                --self->pending_control_requests;
                self->pending_control_bytes -= request_bytes;
                if (connection->closed) return;
                connection->control_busy = false;
                const auto* begin = reinterpret_cast<const std::uint8_t*>(response.data());
                connection->send(std::make_shared<const Bytes>(begin, begin + response.size()), false);
            });
        });
    }

    // ---- server -------------------------------------------------------------

    struct Listener {
        Tcp::acceptor acceptor;
        std::shared_ptr<ssl::context> tls;
        ListenerChannels channels;

        Listener(boost::asio::io_context& io, std::shared_ptr<ssl::context> context, ListenerChannels allowed)
            : acceptor(io), tls(std::move(context)), channels(allowed) {}
    };

    void accept(const std::shared_ptr<Listener>& listener)
    {
        listener->acceptor.async_accept([self = shared_from_this(), listener](const boost::system::error_code& ec, Tcp::socket socket) {
            if (self->stopping || ec == boost::asio::error::operation_aborted) {
                return;
            }
            if (ec) {
                // Typically EMFILE/ENFILE: accepting again at once would spin
                // this thread, which also carries all data and ACK traffic.
                self->record_error("accept failed: " + ec.message());
                auto retry = std::make_shared<boost::asio::steady_timer>(self->io, kAcceptRetryDelay);
                retry->async_wait([self, listener, retry](const boost::system::error_code& wait_ec) {
                    if (!wait_ec && !self->stopping) {
                        self->accept(listener);
                    }
                });
                return;
            }
            // Handshakes in progress count too: they hold a socket and a
            // parser before the peer has authenticated anything.
            std::size_t inbound = self->inbound_handshakes;
            for (const auto& connection : self->connections) {
                inbound += connection->outbound ? 0 : 1;
            }
            if (inbound >= self->limits.max_inbound_connections) {
                ++self->connections_rejected;
                boost::system::error_code ignored;
                socket.close(ignored);
            } else {
                set_no_delay(socket);
                self->handshake_inbound(std::move(socket), listener);
            }
            self->accept(listener);
        });
    }

    void handshake_inbound(Tcp::socket socket, const std::shared_ptr<Listener>& listener)
    {
        auto connection = std::make_shared<Connection>(*this);
        auto request = std::make_shared<http::request<http::string_body>>();
        auto buffer = std::make_shared<boost::beast::flat_buffer>();
        // Counts this handshake until its last handler is gone, whichever
        // stage it ends in (every stage's handler holds a copy of finish).
        ++inbound_handshakes;
        auto pending = std::shared_ptr<void>(nullptr, [self = shared_from_this()](void*) { --self->inbound_handshakes; });
        auto finish = [self = shared_from_this(), connection, request, listener, pending](const boost::system::error_code& ec) {
            if (ec || self->stopping) {
                return;
            }
            const auto target = std::string(request->target());
            const bool data = target.ends_with("/data");
            const bool control = target.ends_with("/control");
            if ((!data && !control) || (data && listener->channels == ListenerChannels::Control) ||
                (control && listener->channels == ListenerChannels::Data)) {
                ++self->connections_rejected;
                // This connection is not registered. Close the socket now;
                // an asynchronous close here could outlive its owner or wait
                // indefinitely for a peer to finish the close handshake.
                connection->close();
                return;
            }
            connection->is_data = target.ends_with("/data");
            connection->claimed_node = std::string((*request)[kNodeHeader]);
            self->register_connection(connection);
        };
        if (listener->tls) {
            connection->tls = std::make_unique<TlsWs>(boost::beast::tcp_stream(std::move(socket)), *listener->tls);
            boost::beast::get_lowest_layer(*connection->tls).expires_after(limits.handshake_timeout);
            connection->tls->next_layer().async_handshake(
                ssl::stream_base::server, [self = shared_from_this(), connection, request, buffer, finish](const boost::system::error_code& ec) {
                    if (ec) {
                        return;
                    }
                    connection->peer = ControlPeer{true, verified_peer_certificate(connection->tls->next_layer().native_handle())};
                    http::async_read(connection->tls->next_layer(), *buffer, *request,
                                     [connection, request, buffer, finish](const boost::system::error_code& read_ec, std::size_t) {
                                         if (read_ec) {
                                             return;
                                         }
                                         boost::beast::get_lowest_layer(*connection->tls).expires_never();
                                         connection->bound_handshake();
                                         connection->decorate();
                                         connection->tls->async_accept(*request, finish);
                                     });
                });
        } else {
            connection->plain = std::make_unique<PlainWs>(boost::beast::tcp_stream(std::move(socket)));
            boost::beast::get_lowest_layer(*connection->plain).expires_after(limits.handshake_timeout);
            http::async_read(connection->plain->next_layer(), *buffer, *request,
                             [connection, request, buffer, finish](const boost::system::error_code& ec, std::size_t) {
                                 if (ec) {
                                     return;
                                 }
                                 boost::beast::get_lowest_layer(*connection->plain).expires_never();
                                 connection->bound_handshake();
                                 connection->decorate();
                                 connection->plain->async_accept(*request, finish);
                             });
        }
    }

    void register_connection(const ConnectionPtr& connection)
    {
        if (connection->tls) {
            const auto& certificate = connection->peer.certificate;
            connection->peer_node = certificate ? node_uuid_of(*certificate).value_or("") : "";
        } else {
            connection->peer_node = !connection->claimed_node.empty() ? connection->claimed_node
                                    : connection->link                ? connection->link->expected_node_uuid
                                                                      : std::string{};
        }
        if (connection->peer.certificate) {
            connection->consumer_key = connection->peer.certificate->fingerprint_sha256;
        } else if (!connection->peer_node.empty()) {
            connection->consumer_key = "node:" + connection->peer_node;
        }
        connections.insert(connection);
        connection->start();
        if (connection->is_data) {
            on_data_connection(*connection);
        }
    }

    // ---- client -------------------------------------------------------------

    // An outbound peer kept connected: the control client (/control and
    // /data) or a data peer (/data only). Replacing or removing a link bumps
    // nothing in place: the old Link object is dropped, so its connections
    // and pending reconnects see they are no longer current.
    struct Link {
        std::string key; // kClientLink or "data:" + url
        ParsedWebSocketUrl url;
        std::shared_ptr<ssl::context> tls;
        bool control{false};
        bool data{true};
        bool reconnect_scheduled{false};
        std::string expected_node_uuid; // data peers over TLS: the producer's identity
    };
    using LinkPtr = std::shared_ptr<Link>;
    static constexpr const char* kClientLink = "client";

    [[nodiscard]] bool current(const LinkPtr& link) const
    {
        const auto it = links.find(link->key);
        return !stopping && it != links.end() && it->second == link;
    }

    void add_link(const LinkPtr& link, std::function<void(std::exception_ptr)> done)
    {
        remove_link(link->key);
        links[link->key] = link;
        connect_link(link, std::move(done));
    }

    void remove_link(const std::string& key)
    {
        const auto it = links.find(key);
        if (it == links.end()) {
            return;
        }
        const auto link = it->second;
        links.erase(it);
        for (const auto& connection : std::vector<ConnectionPtr>(connections.begin(), connections.end())) {
            if (connection->link == link) {
                connection->close();
            }
        }
    }

    // Connects the link's channels; reports through `done` once all finished.
    void connect_link(const LinkPtr& link, std::function<void(std::exception_ptr)> done)
    {
        std::vector<bool> channels;
        if (link->control) channels.push_back(false);
        if (link->data) channels.push_back(true);
        auto pending = std::make_shared<std::size_t>(channels.size());
        auto failure = std::make_shared<std::exception_ptr>();
        auto complete = [done, pending, failure](std::exception_ptr error) {
            if (error && !*failure) {
                *failure = error;
            }
            if (--*pending == 0 && done) {
                done(*failure);
            }
        };
        for (const bool is_data : channels) {
            connect_one(link, is_data, complete);
        }
    }

    void connect_one(const LinkPtr& link, const bool is_data, std::function<void(std::exception_ptr)> complete)
    {
        const auto& url = link->url;
        auto connection = std::make_shared<Connection>(*this);
        connection->outbound = true;
        connection->is_data = is_data;
        connection->link = link;
        const auto target = ws_target_for_path(url, is_data ? "/data" : "/control");
        const auto host = (url.host.find(':') != std::string::npos ? "[" + url.host + "]" : url.host) + ":" + url.port;
        auto fail = [complete](const boost::system::error_code& ec, const char* stage) {
            complete(std::make_exception_ptr(std::runtime_error(std::string("connect failed (") + stage + "): " + ec.message())));
        };
        auto response = std::make_shared<websocket::response_type>();
        auto resolver = std::make_shared<Tcp::resolver>(io);
        resolver->async_resolve(url.host, url.port, [self = shared_from_this(), resolver, connection, link, target, host, complete, fail,
                                                     response](const boost::system::error_code& ec, Tcp::resolver::results_type results) {
            if (ec) {
                return fail(ec, "resolve");
            }
            auto on_ws = [self, connection, link, complete, fail, response](const boost::system::error_code& ws_ec) {
                if (ws_ec) {
                    return fail(ws_ec, "websocket handshake");
                }
                if (!self->current(link)) {
                    connection->close();
                    return complete(nullptr);
                }
                connection->claimed_node = std::string((*response)[kNodeHeader]);
                if (!connection->tls && !link->expected_node_uuid.empty() && !connection->claimed_node.empty() &&
                    connection->claimed_node != link->expected_node_uuid) {
                    const auto error = "data peer " + link->url.host + ":" + link->url.port + " is node " + connection->claimed_node +
                                       ", not node " + link->expected_node_uuid + " (identity mismatch)";
                    self->record_error(error);
                    connection->close();
                    return complete(std::make_exception_ptr(std::runtime_error(error)));
                }
                if (connection->tls) {
                    connection->peer = ControlPeer{true, verified_peer_certificate(connection->tls->next_layer().native_handle())};
                    if (!link->expected_node_uuid.empty() &&
                        check_node_identity(connection->peer.certificate, link->expected_node_uuid) != NodeIdentity::Verified) {
                        const auto presented = connection->peer.certificate
                            ? node_uuid_of(*connection->peer.certificate) : std::nullopt;
                        const auto error = std::string(connection->is_data ? "data peer " : "control peer ") +
                            link->url.host + ":" + link->url.port + " is " +
                            (presented ? "node " + *presented : "not a node certificate") + ", not node " +
                            link->expected_node_uuid + " (certificate identity mismatch)";
                        self->record_error(error);
                        connection->close();
                        return complete(std::make_exception_ptr(std::runtime_error(error)));
                    }
                }
                self->register_connection(connection);
                complete(nullptr);
            };
            if (link->tls) {
                connection->tls = std::make_unique<TlsWs>(boost::beast::tcp_stream(self->io), *link->tls);
                if (!set_tls_server_name(connection->tls->next_layer().native_handle(), link->url.host))
                    return complete(std::make_exception_ptr(std::runtime_error("Could not configure TLS server name.")));
                auto& tcp = boost::beast::get_lowest_layer(*connection->tls);
                tcp.expires_after(self->limits.handshake_timeout);
                tcp.async_connect(results, [connection, target, host, on_ws, fail, response](const boost::system::error_code& c_ec, const auto&) {
                    if (c_ec) {
                        return fail(c_ec, "tcp connect");
                    }
                    set_no_delay(boost::beast::get_lowest_layer(*connection->tls).socket());
                    connection->tls->next_layer().async_handshake(ssl::stream_base::client, [connection, target, host, on_ws, fail, response](const boost::system::error_code& h_ec) {
                        if (h_ec) {
                            return fail(h_ec, "tls handshake");
                        }
                        boost::beast::get_lowest_layer(*connection->tls).expires_never();
                        connection->bound_handshake();
                        connection->decorate();
                        connection->tls->async_handshake(*response, host, target, on_ws);
                    });
                });
            } else {
                connection->plain = std::make_unique<PlainWs>(boost::beast::tcp_stream(self->io));
                auto& tcp = boost::beast::get_lowest_layer(*connection->plain);
                tcp.expires_after(self->limits.handshake_timeout);
                tcp.async_connect(results, [connection, target, host, on_ws, fail, response](const boost::system::error_code& c_ec, const auto&) {
                    if (c_ec) {
                        return fail(c_ec, "tcp connect");
                    }
                    set_no_delay(boost::beast::get_lowest_layer(*connection->plain).socket());
                    boost::beast::get_lowest_layer(*connection->plain).expires_never();
                    connection->bound_handshake();
                    connection->decorate();
                    connection->plain->async_handshake(*response, host, target, on_ws);
                });
            }
        });
    }

    void schedule_reconnect(const LinkPtr& link)
    {
        if (link->reconnect_scheduled || !current(link)) {
            return;
        }
        link->reconnect_scheduled = true;
        auto timer = std::make_shared<boost::asio::steady_timer>(io, kReconnectDelay);
        timer->async_wait([self = shared_from_this(), timer, link](const boost::system::error_code& ec) {
            link->reconnect_scheduled = false;
            if (ec || !self->current(link)) {
                return;
            }
            // Drop the surviving channel (if any) and reconnect all of them.
            for (const auto& connection : std::vector<ConnectionPtr>(self->connections.begin(), self->connections.end())) {
                if (connection->link == link) {
                    connection->close();
                }
            }
            self->connect_link(link, [self, link](const std::exception_ptr& error) {
                if (error) {
                    self->schedule_reconnect(link);
                }
            });
        });
    }

    template <typename F>
    auto run_on_io(F&& f) -> decltype(f())
    {
        using R = decltype(f());
        std::packaged_task<R()> task(std::forward<F>(f));
        auto future = task.get_future();
        boost::asio::post(io, [&task] { task(); });
        return future.get();
    }

    TransportLimits limits;
    std::size_t pending_control_requests{}; // I/O thread only, includes queued and executing handlers
    std::size_t pending_control_bytes{};
    std::size_t pending_control_write_bytes{};
    boost::asio::io_context io;
    std::optional<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> work{io.get_executor()};
    boost::asio::thread_pool control_pool{1};
    std::thread io_thread;
    boost::asio::steady_timer tick_timer{io};
    std::atomic<bool> pump_scheduled{false}; // see schedule_pump()
    std::unique_ptr<stream::SequenceStore> sequences;
    StreamTable table;

    // I/O thread only:
    std::string node_uuid; // this node, announced in handshakes
    bool stopping{false};
    std::size_t inbound_handshakes{0}; // io thread only
    std::array<std::shared_ptr<Listener>, 2> listeners;
    std::unordered_map<std::string, LinkPtr> links;
    std::unordered_set<ConnectionPtr> connections;
    std::unordered_map<std::uint64_t, std::weak_ptr<Connection>> consumer_sources; // consumer handle -> data source (lock: table.mutex)
    // (producer handle, consumer key) -> the connection the consumer receives on (lock: table.mutex).
    std::map<std::pair<std::uint64_t, stream::ConsumerKey>, std::weak_ptr<Connection>> routes;

    std::mutex handler_mutex;
    ControlRequestHandler control_handler;
    std::mutex request_mutex; // one outbound control request at a time
    std::mutex errors_mutex;
    std::deque<std::string> errors;
    std::atomic<std::uint64_t> connections_rejected{0};
    std::atomic<std::uint64_t> messages_sent{0};
    std::atomic<std::uint64_t> messages_received{0};
    std::atomic<std::uint64_t> malformed_messages{0};
    std::atomic<std::uint64_t> unknown_stream_packets{0};
};

BeastRuntimeNetEndpoint::BeastRuntimeNetEndpoint(TransportLimits limits, std::string state_dir)
    : impl_(std::make_shared<Impl>(limits, std::move(state_dir)))
{
    impl_->start();
}

BeastRuntimeNetEndpoint::~BeastRuntimeNetEndpoint()
{
    impl_->stop();
}

auto BeastRuntimeNetEndpoint::backend_name() const -> std::string
{
    return "beast";
}

void BeastRuntimeNetEndpoint::set_node_uuid(const std::string& node_uuid)
{
    impl_->run_on_io([&] { impl_->node_uuid = node_uuid; });
}

auto BeastRuntimeNetEndpoint::configure_server(const std::uint16_t port, const TlsConfig& tls, const std::string& bind_address,
                                               const ListenerChannels channels)
    -> std::uint16_t
{
    std::shared_ptr<ssl::context> context;
    if (tls.enabled) {
        if (tls.cert_file.empty() || tls.key_file.empty() || tls.ca_file.empty()) {
            throw std::invalid_argument("TLS server requires cert_file, key_file, and ca_file.");
        }
        context = std::make_shared<ssl::context>(ssl::context::tls_server);
        context->set_options(ssl::context::default_workarounds | ssl::context::no_sslv2 | ssl::context::single_dh_use);
        context->use_certificate_chain_file(tls.cert_file);
        context->use_private_key_file(tls.key_file, ssl::context::pem);
        context->load_verify_file(tls.ca_file);
        context->set_verify_mode(tls.require_client_cert ? (ssl::verify_peer | ssl::verify_fail_if_no_peer_cert) : ssl::verify_peer);
        // With peer verification OpenSSL resumes a session only within a session id context;
        // without one it refuses every resumed handshake with a fatal internal_error alert
        // (JSSE clients resume on every reconnect). One context per kind of listener: a
        // session keeps the verified client certificate, so it resumes only on a listener
        // with the same policy.
        const std::string_view session_context = channels == ListenerChannels::Data      ? "s7transport/data"
                                                 : channels == ListenerChannels::Control ? "s7transport/control"
                                                                                         : "s7transport/shared";
        SSL_CTX_set_session_id_context(context->native_handle(), reinterpret_cast<const unsigned char*>(session_context.data()),
                                       static_cast<unsigned int>(session_context.size()));
    }
    return impl_->run_on_io([&]() -> std::uint16_t {
        auto& slot = impl_->listeners[channels == ListenerChannels::Data ? 1 : 0];
        if (slot) {
            const auto listening = slot->acceptor.local_endpoint().port();
            if ((port == 0 || listening == port) && slot->channels == channels) {
                return listening;
            }
            throw std::logic_error("BeastRuntimeNetEndpoint server is already listening on another port.");
        }
        auto listener = std::make_shared<Impl::Listener>(impl_->io, context, channels);
        auto& acceptor = listener->acceptor;
        const auto address = boost::asio::ip::make_address(
            !bind_address.empty() ? bind_address : (context ? std::string("0.0.0.0") : std::string("127.0.0.1")));
        const Tcp::endpoint endpoint(address, port);
        acceptor.open(endpoint.protocol());
        acceptor.set_option(Tcp::acceptor::reuse_address(true));
        acceptor.bind(endpoint);
        acceptor.listen();
        slot = listener;
        impl_->accept(listener);
        return acceptor.local_endpoint().port();
    });
}

auto BeastRuntimeNetEndpoint::configure_data_server(const std::uint16_t port, const TlsConfig& tls,
                                                    const std::string& bind_address) -> std::uint16_t
{
    return configure_server(port, tls, bind_address, ListenerChannels::Data);
}

namespace {

auto make_client_tls(const ParsedWebSocketUrl& url, const TlsConfig& tls) -> std::shared_ptr<ssl::context>
{
    if (!url.secure && !tls.enabled) {
        return nullptr;
    }
    if (tls.cert_file.empty() || tls.key_file.empty() || tls.ca_file.empty()) {
        throw std::invalid_argument("TLS client requires cert_file, key_file, and ca_file.");
    }
    // Trust only the configured S7 CA, never the system store: a peer
    // without an expected node UUID (s7ctl info/config/...) would otherwise
    // accept any publicly trusted certificate.
    auto context = std::make_shared<ssl::context>(ssl::context::tls_client);
    context->use_certificate_chain_file(tls.cert_file);
    context->use_private_key_file(tls.key_file, ssl::context::pem);
    context->load_verify_file(tls.ca_file);
    context->set_verify_mode(ssl::verify_peer);
    return context;
}

} // namespace

void BeastRuntimeNetEndpoint::configure_client(const std::string& url, const TlsConfig& tls, const bool connect_data, std::string expected_node_uuid)
{
    auto link = std::make_shared<Impl::Link>();
    link->key = Impl::kClientLink;
    link->expected_node_uuid = std::move(expected_node_uuid);
    link->url = parse_ws_url(url);
    link->tls = make_client_tls(link->url, tls);
    link->control = true;
    link->data = connect_data;
    auto result = std::make_shared<std::promise<void>>();
    auto future = result->get_future();
    boost::asio::post(impl_->io, [impl = impl_, link, result] {
        impl->add_link(link, [impl, link, result](const std::exception_ptr& error) {
            if (error) {
                impl->remove_link(link->key);
                result->set_exception(error);
            } else {
                result->set_value();
            }
        });
    });
    future.get();
}

void BeastRuntimeNetEndpoint::set_data_peers(const std::vector<DataPeer>& peers, const TlsConfig& tls)
{
    std::vector<std::shared_ptr<Impl::Link>> wanted;
    for (const auto& peer : peers) {
        auto link = std::make_shared<Impl::Link>();
        link->key = "data:" + peer.url + "#" + peer.node_uuid;
        link->url = parse_ws_url(peer.url);
        if (peer.trusted_plaintext && link->url.secure) {
            throw std::invalid_argument("trusted_plaintext data requires a ws:// endpoint.");
        }
        if (!peer.trusted_plaintext && tls.enabled && !link->url.secure) {
            throw std::invalid_argument("Plaintext data with TLS node credentials requires explicit trusted_plaintext permission.");
        }
        link->tls = make_client_tls(link->url, peer.trusted_plaintext ? TlsConfig{} : tls);
        link->expected_node_uuid = peer.node_uuid;
        wanted.push_back(std::move(link));
    }
    impl_->run_on_io([&] {
        std::vector<std::string> obsolete;
        for (const auto& [key, _] : impl_->links) {
            const bool keep = std::ranges::any_of(wanted, [&](const auto& link) { return link->key == key; });
            if (key != Impl::kClientLink && !keep) {
                obsolete.push_back(key);
            }
        }
        for (const auto& key : obsolete) {
            impl_->remove_link(key);
        }
        for (const auto& link : wanted) {
            const auto existing = impl_->links.find(link->key);
            if (existing != impl_->links.end() && !existing->second->reconnect_scheduled) {
                continue; // connected or already dialing
            }
            // A redeployment may follow a peer restart. Retry immediately and
            // let the pending reconnect timer expire against the replaced link.
            impl_->add_link(link, [impl = impl_, link](const std::exception_ptr& error) {
                if (error) {
                    impl->schedule_reconnect(link);
                }
            });
        }
    });
}

auto BeastRuntimeNetEndpoint::server_certificate() const -> std::optional<PeerCertificate>
{
    return impl_->run_on_io([&]() -> std::optional<PeerCertificate> {
        for (const auto& connection : impl_->connections) {
            if (connection->link && connection->link->key == Impl::kClientLink && !connection->is_data && !connection->closed) {
                return connection->peer.certificate;
            }
        }
        return std::nullopt;
    });
}

void BeastRuntimeNetEndpoint::set_control_request_handler(ControlRequestHandler handler)
{
    std::lock_guard lock(impl_->handler_mutex);
    impl_->control_handler = std::move(handler);
}

auto BeastRuntimeNetEndpoint::request_control_json(const std::string& request_json, const std::chrono::milliseconds timeout) -> std::string
{
    if (timeout <= std::chrono::milliseconds::zero() || request_json.size() > kMaxControlMessageBytes)
        throw std::invalid_argument("Control request exceeds its size limit or has a nonpositive timeout");
    std::lock_guard serialize(impl_->request_mutex);
    auto response = std::make_shared<std::promise<std::string>>();
    auto future = response->get_future();
    boost::asio::post(impl_->io, [impl = impl_, response, request_json] {
        for (const auto& connection : impl->connections) {
            if (connection->link && connection->link->key == Impl::kClientLink && !connection->is_data && !connection->closed) {
                connection->pending_response = response;
                const auto* begin = reinterpret_cast<const std::uint8_t*>(request_json.data());
                connection->send(std::make_shared<const Bytes>(begin, begin + request_json.size()), false);
                return;
            }
        }
        response->set_exception(std::make_exception_ptr(std::runtime_error("control channel is not connected")));
    });
    if (future.wait_for(timeout) != std::future_status::ready) {
        // Retire the entire connection before another request can acquire the
        // mutex. A late reply must never satisfy a subsequent request.
        impl_->run_on_io([&] {
            for (const auto& connection : std::vector<Impl::ConnectionPtr>(impl_->connections.begin(), impl_->connections.end()))
                if (connection->pending_response == response) connection->close();
        });
        throw std::runtime_error("control request timed out");
    }
    return future.get();
}

std::vector<FrameTraceEvent> BeastRuntimeNetEndpoint::frame_trace() const {
    std::lock_guard lock(impl_->table.mutex);
    return impl_->table.trace ? impl_->table.trace->snapshot() : std::vector<FrameTraceEvent>{};
}

auto BeastRuntimeNetEndpoint::open_producer(const stream::StreamConfig& config) -> StreamHandle
{
    return impl_->table.open(config, StreamRole::Producer);
}

auto BeastRuntimeNetEndpoint::open_consumer(const stream::StreamConfig& config) -> StreamHandle
{
    return impl_->table.open(config, StreamRole::Consumer);
}

auto BeastRuntimeNetEndpoint::open_frame_producer(const FrameStreamConfig& config) -> StreamHandle { return impl_->table.open_frame(config, StreamRole::Producer); }
auto BeastRuntimeNetEndpoint::open_frame_consumer(const FrameStreamConfig& config) -> StreamHandle { return impl_->table.open_frame(config, StreamRole::Consumer); }
auto BeastRuntimeNetEndpoint::publish_frames(StreamHandle handle, const void* values, std::size_t count, Clock::time_point due) -> frames::PublishResult { return impl_->table.publish_frames(handle, values, count, false, due); }
frames::PublishResult BeastRuntimeNetEndpoint::publish_frame_packet(StreamHandle handle, const void* values,
                                                                    std::size_t count, Clock::time_point due) {
    return impl_->table.publish_frames(handle, values, count, true, due);
}
auto BeastRuntimeNetEndpoint::receive_frames(StreamHandle handle, void* values, std::size_t count, Clock::time_point due) -> frames::ReceiveResult { return impl_->table.receive_frames(handle, values, count, due, {}); }
std::unique_ptr<FrameReader> BeastRuntimeNetEndpoint::make_frame_reader(StreamHandle handle) {
    return impl_->table.make_reader(handle, [impl = impl_, handle](PacketFrameReader& cursor, Clock::time_point due) {
        return impl->table.receive_frames(handle, nullptr, 1, due, {}, &cursor).status;
    });
}
std::size_t BeastRuntimeNetEndpoint::await_frame_batch(StreamHandle handle, Clock::time_point wake, const std::function<bool()>& interrupted) {
    return impl_->table.await_frame_batch(handle, wake, interrupted);
}
void BeastRuntimeNetEndpoint::fault_frames(StreamHandle handle) { impl_->table.fault_frames(handle); }

void BeastRuntimeNetEndpoint::close_stream(const StreamHandle handle)
{
    impl_->table.close(handle);
}

auto BeastRuntimeNetEndpoint::publish(const StreamHandle handle, const void* elements, const std::size_t count,
                                   const std::span<const wire::TimestampRecord> times, Clock::time_point due) -> PublishResult
{
    return impl_->table.publish(handle, elements, count, times, due);
}

auto BeastRuntimeNetEndpoint::receive(const StreamHandle handle, void* elements, const std::size_t count, Clock::time_point due) -> ReceiveResult
{
    return impl_->table.receive(handle, elements, count, due);
}

auto BeastRuntimeNetEndpoint::stream_statuses() const -> std::vector<StreamStatus>
{
    return impl_->table.statuses();
}

void BeastRuntimeNetEndpoint::set_clock_usable(const bool usable)
{
    impl_->table.set_clock_usable(usable);
}

void BeastRuntimeNetEndpoint::set_discard_production(const bool discard)
{
    impl_->table.discard_production = discard;
}

void BeastRuntimeNetEndpoint::note_on_all_streams(const stream::FaultCode code, const std::string& detail)
{
    impl_->table.note_all(code, detail);
}

auto BeastRuntimeNetEndpoint::recover_stream(const wire::StreamId& stream_id) -> bool
{
    const bool found = impl_->table.recover(stream_id);
    std::lock_guard lock(impl_->table.mutex);
    impl_->table.for_each([&](StreamEntry& entry) {
        if (entry.config.stream_id != stream_id) return;
        if (entry.producer) {
            impl_->table.on_producer_data(entry);
        } else if (entry.consumer && !entry.frame && impl_->table.on_consumer_opened) {
            // A recovered consumer RESUMEs from its position (wire protocol 12.1 item 3):
            // the producer resends what it still holds and its send log follows this
            // consumer again. Without it, packets the faulted consumer dropped were never
            // resent, and a producer whose log they filled could not recover.
            impl_->table.on_consumer_opened(entry);
        }
    });
    return found;
}

auto BeastRuntimeNetEndpoint::take_transport_errors() -> std::vector<std::string>
{
    std::lock_guard lock(impl_->errors_mutex);
    std::vector<std::string> result(std::make_move_iterator(impl_->errors.begin()), std::make_move_iterator(impl_->errors.end()));
    impl_->errors.clear();
    return result;
}

auto BeastRuntimeNetEndpoint::stats() const -> TransportStats
{
    TransportStats stats;
    impl_->run_on_io([&] {
        for (const auto& connection : impl_->connections) {
            if (connection->is_data) {
                ++stats.data_connections;
            } else {
                ++stats.control_connections;
            }
        }
    });
    stats.connections_rejected = impl_->connections_rejected.load();
    stats.messages_sent = impl_->messages_sent.load();
    stats.messages_received = impl_->messages_received.load();
    stats.malformed_messages = impl_->malformed_messages.load();
    stats.unknown_stream_packets = impl_->unknown_stream_packets.load();
    return stats;
}

} // namespace s7::transport
