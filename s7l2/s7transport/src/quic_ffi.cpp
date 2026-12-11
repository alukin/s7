// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
// Nonblocking C interface for language runtimes. One event loop owns each
// handle. Returned pointers are valid until the next operation on that handle.
#include "http3_websocket.hpp"
#include "quic_tls.hpp"
#include <s7/quic.h>
#include "s7/tls_server_name.hpp"
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <openssl/err.h>
#include <cstring>

namespace {
using namespace s7::transport;
using Udp = boost::asio::ip::udp;
using Ssl = std::unique_ptr<SSL, decltype(&SSL_free)>;
struct Datagram {
    boost::asio::io_context io;
    Udp::socket socket{io};
};
struct Listener {
    std::shared_ptr<Datagram> udp{std::make_shared<Datagram>()};
    Ssl ssl{nullptr, SSL_free};
    ListenerChannels channels;
};
struct Stream {
    std::shared_ptr<Datagram> udp;
    Ssl ssl{nullptr, SSL_free};
    std::unique_ptr<detail::Http3WebSocket> ws;
    bool client{}, requested{};
    ListenerChannels channels{ListenerChannels::Both};
    std::string authority, path;
    std::vector<uint8_t> received, certificate;
};
thread_local std::string last_error;

template<typename F, typename R>
auto checked(F&& f, R failed) noexcept -> R
{
    try { ERR_clear_error(); last_error.clear(); return f(); }
    catch (const std::exception& e) { last_error = e.what(); return failed; }
}

auto credentials(const char* ca, const char* cert, const char* key, bool required) -> TlsConfig
{
    return {.enabled = true, .cert_file = cert, .key_file = key, .ca_file = ca, .require_client_cert = required};
}
}

extern "C" {
const char* s7q_error() { return last_error.c_str(); }

void* s7q_listen(const char* host, unsigned short port, const char* ca, const char* cert, const char* key,
                 int control, int data, int required)
{
    return checked([&]() -> void* {
        auto l = std::make_unique<Listener>();
        l->channels = control && data ? ListenerChannels::Both : control ? ListenerChannels::Control : ListenerChannels::Data;
        auto ctx = detail::quic_server_context(credentials(ca, cert, key, required != 0), l->channels);
        if (!SSL_CTX_set_domain_flags(ctx.get(), SSL_DOMAIN_FLAG_MULTI_THREAD)) throw std::runtime_error("QUIC concurrency unavailable.");
        const Udp::endpoint address(boost::asio::ip::make_address(host), port);
        l->udp->socket.open(address.protocol());
        l->udp->socket.bind(address);
        l->ssl.reset(SSL_new_listener(ctx.get(), 0));
        if (!l->ssl || !SSL_set_fd(l->ssl.get(), static_cast<int>(l->udp->socket.native_handle())) ||
            !SSL_set_blocking_mode(l->ssl.get(), 0) || !SSL_listen(l->ssl.get())) throw std::runtime_error("QUIC listen failed.");
        return l.release();
    }, static_cast<void*>(nullptr));
}
unsigned short s7q_port(void* handle) { return static_cast<Listener*>(handle)->udp->socket.local_endpoint().port(); }
void s7q_stop(void* handle) { delete static_cast<Listener*>(handle); }

void* s7q_accept(void* handle)
{
    return checked([&]() -> void* {
        auto& l = *static_cast<Listener*>(handle);
        if (!SSL_handle_events(l.ssl.get())) throw std::runtime_error("QUIC listener failed.");
        Ssl accepted(SSL_accept_connection(l.ssl.get(), SSL_ACCEPT_CONNECTION_NO_BLOCK), SSL_free);
        if (!accepted) return nullptr;
        auto s = std::make_unique<Stream>();
        s->udp = l.udp;
        s->ssl = std::move(accepted);
        s->channels = l.channels;
        return s.release();
    }, static_cast<void*>(nullptr));
}

void* s7q_dial(const char* host, unsigned short port, const char* path, const char* ca, const char* cert, const char* key)
{
    return checked([&]() -> void* {
        auto s = std::make_unique<Stream>();
        s->udp = std::make_shared<Datagram>();
        s->client = true;
        s->path = path;
        const auto address = Udp::resolver(s->udp->io).resolve(host, std::to_string(port)).begin()->endpoint();
        s->authority = (std::strchr(host, ':') ? "[" + std::string(host) + "]" : host) + ":" + std::to_string(port);
        auto ctx = detail::quic_client_context(credentials(ca, cert, key, false));
        s->udp->socket.open(address.protocol());
        s->ssl.reset(SSL_new(ctx.get()));
        if (!s->ssl || !set_tls_server_name(s->ssl.get(), host) ||
            !SSL_set_fd(s->ssl.get(), static_cast<int>(s->udp->socket.native_handle())) ||
            !SSL_set_feature_request_uint(s->ssl.get(), SSL_VALUE_QUIC_IDLE_TIMEOUT, 5000) ||
            !SSL_set1_initial_peer_addr(s->ssl.get(), reinterpret_cast<const BIO_ADDR*>(address.data())) ||
            !SSL_set_blocking_mode(s->ssl.get(), 0)) throw std::runtime_error("QUIC dial failed.");
        return s.release();
    }, static_cast<void*>(nullptr));
}

// -1 error, 0 opening, 1 open, 2 end of stream
int s7q_step(void* handle)
{
    return checked([&] {
        auto& s = *static_cast<Stream*>(handle);
        if (!SSL_handle_events(s.ssl.get())) throw std::runtime_error("QUIC connection failed.");
        if (!s.ws) {
            const int result = s.client ? SSL_connect(s.ssl.get()) : SSL_accept(s.ssl.get());
            if (result != 1) {
                const auto error = SSL_get_error(s.ssl.get(), result);
                if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE) return 0;
                throw std::runtime_error("QUIC TLS handshake failed.");
            }
            s.ws = std::make_unique<detail::Http3WebSocket>(s.ssl.get(), s.client, s.channels);
            if (auto* peer = SSL_get0_peer_certificate(s.ssl.get())) {
                const auto size = i2d_X509(peer, nullptr);
                if (size <= 0) throw std::runtime_error("Invalid peer certificate.");
                s.certificate.resize(static_cast<size_t>(size));
                auto* out = s.certificate.data();
                if (i2d_X509(peer, &out) != size) throw std::runtime_error("Peer certificate encoding failed.");
            }
        }
        s.ws->advance();
        if (s.client && s.ws->can_connect() && !s.requested) {
            s.ws->connect(s.authority, s.path);
            s.requested = true;
        }
        if (s.ws->ended() && !s.ws->open()) throw std::runtime_error("QUIC connection closed before CONNECT admission.");
        return s.ws->ended() ? 2 : s.ws->open() ? 1 : 0;
    }, -1);
}
const char* s7q_server_name(void* handle)
{
    return SSL_get_servername(static_cast<Stream*>(handle)->ssl.get(), TLSEXT_NAMETYPE_host_name);
}
const char* s7q_path(void* handle) { return static_cast<Stream*>(handle)->ws->path().c_str(); }
size_t s7q_peer(void* handle, const uint8_t** out)
{
    auto& cert = static_cast<Stream*>(handle)->certificate;
    *out = cert.data();
    return cert.size();
}
size_t s7q_read(void* handle, const uint8_t** out)
{
    auto& s = *static_cast<Stream*>(handle);
    s.received = s.ws->receive();
    *out = s.received.data();
    return s.received.size();
}
int s7q_write(void* handle, const uint8_t* data, size_t size)
{
    return checked([&] {
        auto& s = *static_cast<Stream*>(handle);
        if (!s.ws->drained()) return 0;
        s.ws->send({data, data + size});
        return 1;
    }, -1);
}
int s7q_drained(void* handle) { return static_cast<Stream*>(handle)->ws->drained(); }
void s7q_close(void* handle)
{
    std::unique_ptr<Stream> s(static_cast<Stream*>(handle));
    if (s) SSL_shutdown_ex(s->ssl.get(), SSL_SHUTDOWN_FLAG_NO_BLOCK | SSL_SHUTDOWN_FLAG_NO_STREAM_FLUSH | SSL_SHUTDOWN_FLAG_RAPID, nullptr, 0);
}
}

#ifdef S7_QUIC_JNI
#include <jni.h>
namespace {
class JavaText {
public:
    JavaText(JNIEnv* env, jstring text) : env_(env), text_(text), value_(env->GetStringUTFChars(text, nullptr)) {}
    ~JavaText() { if (value_) env_->ReleaseStringUTFChars(text_, value_); }
    operator const char*() const { return value_ ? value_ : ""; }
private:
    JNIEnv* env_;
    jstring text_;
    const char* value_;
};

void java_error(JNIEnv* env)
{
    env->ThrowNew(env->FindClass("java/io/IOException"), s7q_error());
}
auto java_bytes(JNIEnv* env, const uint8_t* p, size_t n) -> jbyteArray
{
    auto result = env->NewByteArray(static_cast<jsize>(n));
    if (result && n) env->SetByteArrayRegion(result, 0, static_cast<jsize>(n), reinterpret_cast<const jbyte*>(p));
    return result;
}
}
extern "C" {
JNIEXPORT jlong JNICALL Java_s7_net_Quic_listen(JNIEnv* e, jclass, jstring host, jint port, jstring ca, jstring cert, jstring key) {
    auto p = s7q_listen(JavaText(e, host), static_cast<unsigned short>(port), JavaText(e, ca), JavaText(e, cert), JavaText(e, key), 0, 1, 1);
    if (!p) java_error(e);
    return reinterpret_cast<jlong>(p);
}
JNIEXPORT jlong JNICALL Java_s7_net_Quic_dial(JNIEnv* e, jclass, jstring host, jint port, jstring path, jstring ca, jstring cert, jstring key) {
    auto p = s7q_dial(JavaText(e, host), static_cast<unsigned short>(port), JavaText(e, path), JavaText(e, ca), JavaText(e, cert), JavaText(e, key));
    if (!p) java_error(e);
    return reinterpret_cast<jlong>(p);
}
JNIEXPORT jint JNICALL Java_s7_net_Quic_port(JNIEnv*, jclass, jlong p) { return s7q_port(reinterpret_cast<void*>(p)); }
JNIEXPORT jlong JNICALL Java_s7_net_Quic_accept(JNIEnv* e, jclass, jlong p) {
    auto accepted = s7q_accept(reinterpret_cast<void*>(p));
    if (!accepted && *s7q_error()) java_error(e);
    return reinterpret_cast<jlong>(accepted);
}
JNIEXPORT void JNICALL Java_s7_net_Quic_stop(JNIEnv*, jclass, jlong p) { s7q_stop(reinterpret_cast<void*>(p)); }
JNIEXPORT void JNICALL Java_s7_net_Quic_release(JNIEnv*, jclass, jlong p) { s7q_close(reinterpret_cast<void*>(p)); }
JNIEXPORT jint JNICALL Java_s7_net_Quic_step(JNIEnv* e, jclass, jlong p) {
    auto status = s7q_step(reinterpret_cast<void*>(p));
    if (status < 0) java_error(e);
    return status;
}
JNIEXPORT jbyteArray JNICALL Java_s7_net_Quic_certificate(JNIEnv* e, jclass, jlong p) {
    const uint8_t* der{};
    const auto n = s7q_peer(reinterpret_cast<void*>(p), &der);
    return java_bytes(e, der, n);
}
JNIEXPORT jbyteArray JNICALL Java_s7_net_Quic_read(JNIEnv* e, jclass, jlong p) {
    const uint8_t* data{};
    const auto n = s7q_read(reinterpret_cast<void*>(p), &data);
    return java_bytes(e, data, n);
}
JNIEXPORT jboolean JNICALL Java_s7_net_Quic_write(JNIEnv* e, jclass, jlong p, jbyteArray bytes) {
    auto* data = e->GetByteArrayElements(bytes, nullptr);
    if (!data) return false;
    auto status = s7q_write(reinterpret_cast<void*>(p), reinterpret_cast<uint8_t*>(data), static_cast<size_t>(e->GetArrayLength(bytes)));
    e->ReleaseByteArrayElements(bytes, data, JNI_ABORT);
    if (status < 0) java_error(e);
    return status > 0;
}
}
#endif
