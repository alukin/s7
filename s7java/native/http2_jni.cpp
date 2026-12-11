// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "http2_tunnel.hpp"
#include <jni.h>
#include <stdexcept>

using s7::transport::detail::Http2Tunnel;
namespace {
auto& tunnel(jlong h) { return *reinterpret_cast<Http2Tunnel*>(h); }
std::string text(JNIEnv* env, jstring s) {
    const char* value = env->GetStringUTFChars(s, nullptr);
    if (!value) throw std::runtime_error("could not read Java string");
    std::string result(value);
    env->ReleaseStringUTFChars(s, value);
    return result;
}
auto array(JNIEnv* env, const std::vector<uint8_t>& value) {
    auto result = env->NewByteArray(static_cast<jsize>(value.size()));
    if (result && !value.empty()) env->SetByteArrayRegion(result, 0, static_cast<jsize>(value.size()),
                                                          reinterpret_cast<const jbyte*>(value.data()));
    return result;
}
template<class F, class T> T checked(JNIEnv* env, F f, T failure) {
    try { return f(); }
    catch (const std::exception& e) {
        if (!env->ExceptionCheck()) env->ThrowNew(env->FindClass("java/io/IOException"), e.what());
        return failure;
    }
}
}
extern "C" {
JNIEXPORT jlong JNICALL Java_s7_net_Http2_create(JNIEnv* env, jclass, jboolean client, jboolean tls, jstring node,
                                                  jstring authority, jstring path) {
    return checked(env, [&] { return reinterpret_cast<jlong>(new Http2Tunnel(client, tls, false, true,
                      text(env,node), text(env,authority), text(env,path))); }, jlong{});
}
JNIEXPORT void JNICALL Java_s7_net_Http2_destroy(JNIEnv*, jclass, jlong h) { delete &tunnel(h); }
JNIEXPORT jboolean JNICALL Java_s7_net_Http2_open(JNIEnv*, jclass, jlong h) { return tunnel(h).open(); }
JNIEXPORT jboolean JNICALL Java_s7_net_Http2_done(JNIEnv*, jclass, jlong h) { return tunnel(h).ended() || tunnel(h).refused(); }
JNIEXPORT jboolean JNICALL Java_s7_net_Http2_drained(JNIEnv*, jclass, jlong h) { return tunnel(h).drained(); }
JNIEXPORT jstring JNICALL Java_s7_net_Http2_peer(JNIEnv* env, jclass, jlong h) { return env->NewStringUTF(tunnel(h).peer_node().c_str()); }
JNIEXPORT jstring JNICALL Java_s7_net_Http2_path(JNIEnv* env, jclass, jlong h) { return env->NewStringUTF(tunnel(h).path().c_str()); }
JNIEXPORT jbyteArray JNICALL Java_s7_net_Http2_output(JNIEnv* env, jclass, jlong h) {
    return checked(env, [&] { return array(env, tunnel(h).output()); }, jbyteArray{});
}
JNIEXPORT jbyteArray JNICALL Java_s7_net_Http2_feed(JNIEnv* env, jclass, jlong h, jbyteArray input, jint n) {
    return checked(env, [&] {
        std::vector<uint8_t> bytes(n);
        env->GetByteArrayRegion(input, 0, n, reinterpret_cast<jbyte*>(bytes.data()));
        tunnel(h).receive(bytes);
        return array(env, tunnel(h).read());
    }, jbyteArray{});
}
JNIEXPORT void JNICALL Java_s7_net_Http2_submit(JNIEnv* env, jclass, jlong h, jbyteArray a, jboolean end) {
    checked(env, [&] {
        std::vector<uint8_t> bytes(env->GetArrayLength(a));
        env->GetByteArrayRegion(a, 0, static_cast<jsize>(bytes.size()), reinterpret_cast<jbyte*>(bytes.data()));
        tunnel(h).write(std::move(bytes), end);
        return true;
    }, false);
}
}
