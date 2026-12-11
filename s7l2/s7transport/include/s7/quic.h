// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Each handle has one owner. Serialize calls per handle. Pointers returned
   by read/peer/path are borrowed. Copy before the next call on that handle.
   Error text belongs to the calling thread. */
const char* s7q_error(void);
void* s7q_listen(const char* host, unsigned short port, const char* ca, const char* certificate,
                 const char* key, int control, int data, int require_client_certificate);
unsigned short s7q_port(void* listener);
void* s7q_accept(void* listener);
void s7q_stop(void* listener);
void* s7q_dial(const char* host, unsigned short port, const char* path, const char* ca,
               const char* certificate, const char* key);
/* -1 error, 0 handshake in progress, 1 open, 2 end of stream. */
int s7q_step(void* stream);
const char* s7q_server_name(void* stream);
const char* s7q_path(void* stream);
size_t s7q_peer(void* stream, const uint8_t** der);
size_t s7q_read(void* stream, const uint8_t** bytes);
int s7q_write(void* stream, const uint8_t* data, size_t size);
int s7q_drained(void* stream);
void s7q_close(void* stream);
#ifdef __cplusplus
}
#endif
