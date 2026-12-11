// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Package s7quic carries RFC 6455 frames on RFC 9220 HTTP/3 streams.
package s7quic

import (
	"context"
	"crypto/tls"
	"errors"
	"fmt"
	"net/http"
	"net/url"

	"github.com/quic-go/quic-go"
	"github.com/quic-go/quic-go/http3"
)

// ServerTLS requests a verified client certificate on shared listeners. Accept
// checks the resulting verified chain before admitting a data stream.
func ServerTLS(config *tls.Config) (*tls.Config, error) {
	if config == nil || config.ClientCAs == nil || len(config.Certificates) == 0 {
		return nil, errors.New("QUIC listener needs a node certificate and trusted client roots")
	}
	cfg := config.Clone()
	cfg.MinVersion = tls.VersionTLS13
	if cfg.ClientAuth != tls.RequireAndVerifyClientCert {
		cfg.ClientAuth = tls.VerifyClientCertIfGiven
	}
	return http3.ConfigureTLSConfig(cfg), nil
}

// Accept upgrades a routed request. The caller selects data according to its
// listener and route and supplies response metadata before calling Accept.
func Accept(w http.ResponseWriter, r *http.Request, data bool) (*http3.Stream, error) {
	refuse := func(status int, message string) (*http3.Stream, error) {
		http.Error(w, message, status)
		return nil, errors.New(message)
	}
	h3, ok := w.(http3.HTTPStreamer)
	if !ok || r.ProtoMajor != 3 || r.Method != http.MethodConnect || r.Proto != "websocket" {
		return refuse(http.StatusBadRequest, "expected HTTP/3 WebSocket extended CONNECT")
	}
	if r.TLS == nil || r.TLS.NegotiatedProtocol != http3.NextProtoH3 {
		return refuse(http.StatusForbidden, "HTTP/3 TLS session required")
	}
	if data && len(r.TLS.VerifiedChains) == 0 {
		return refuse(http.StatusForbidden, "data requires a verified client certificate")
	}
	if versions := r.Header.Values("Sec-WebSocket-Version"); len(versions) != 1 || versions[0] != "13" {
		w.Header().Set("Sec-WebSocket-Version", "13")
		return refuse(http.StatusBadRequest, "unsupported WebSocket version")
	}
	for _, key := range []string{"Upgrade", "Connection", "Sec-WebSocket-Key", "Sec-WebSocket-Accept"} {
		if len(r.Header.Values(key)) != 0 {
			return refuse(http.StatusBadRequest, "invalid HTTP/3 WebSocket header")
		}
	}
	w.WriteHeader(http.StatusOK)
	if err := http.NewResponseController(w).Flush(); err != nil {
		return nil, err
	}
	return h3.HTTPStream(), nil
}

// Open starts a WebSocket on an established QUIC connection. quic-go checks
// SETTINGS_ENABLE_CONNECT_PROTOCOL before emitting the extended CONNECT.
func Open(ctx context.Context, conn *http3.ClientConn, endpoint *url.URL, metadata http.Header) (*http3.RequestStream, http.Header, error) {
	if endpoint == nil || endpoint.Scheme != "https" || endpoint.Host == "" || endpoint.User != nil || endpoint.Fragment != "" {
		return nil, nil, errors.New("expected an HTTPS endpoint with an authority")
	}
	header := metadata.Clone()
	if header == nil {
		header = make(http.Header)
	}
	header.Set("Sec-WebSocket-Version", "13")
	req := &http.Request{Method: http.MethodConnect, Proto: "websocket", URL: endpoint, Host: endpoint.Host, Header: header}
	stream, err := conn.OpenRequestStream(ctx)
	if err != nil {
		return nil, nil, err
	}
	// OpenRequestStream's context only bounds stream allocation. Keep CONNECT
	// cancellable while waiting for peer settings and the response headers.
	cancelled := make(chan struct{})
	stop := context.AfterFunc(ctx, func() {
		stream.CancelRead(quic.StreamErrorCode(http3.ErrCodeRequestCanceled))
		stream.CancelWrite(quic.StreamErrorCode(http3.ErrCodeRequestCanceled))
		close(cancelled)
	})
	var response *http.Response
	if err = stream.SendRequestHeader(req); err == nil {
		response, err = stream.ReadResponse()
	}
	if !stop() {
		<-cancelled
		err = ctx.Err()
	}
	if err == nil && (response.StatusCode < 200 || response.StatusCode >= 300) {
		err = fmt.Errorf("WebSocket CONNECT returned HTTP %d", response.StatusCode)
	}
	if err != nil {
		stream.CancelRead(quic.StreamErrorCode(http3.ErrCodeRequestCanceled))
		stream.CancelWrite(quic.StreamErrorCode(http3.ErrCodeRequestCanceled))
		return nil, nil, err
	}
	return stream, response.Header, nil
}
