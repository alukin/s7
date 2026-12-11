// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

package s7quic

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"io"
	"math/big"
	"net"
	"net/http"
	"net/url"
	"strings"
	"testing"
	"time"

	"github.com/quic-go/quic-go"
	"github.com/quic-go/quic-go/http3"
)

func issue(t *testing.T, id int64, parent *tls.Certificate) tls.Certificate {
	t.Helper()
	pk, sk, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	template := &x509.Certificate{SerialNumber: big.NewInt(id), Subject: pkix.Name{CommonName: "S7 test"},
		NotBefore: time.Now().Add(-time.Hour), NotAfter: time.Now().Add(time.Hour),
		KeyUsage: x509.KeyUsageDigitalSignature, BasicConstraintsValid: true}
	signer := sk
	ca := template
	if parent == nil {
		template.IsCA = true
		template.KeyUsage |= x509.KeyUsageCertSign
	} else {
		ca, signer = parent.Leaf, parent.PrivateKey.(ed25519.PrivateKey)
		template.IPAddresses = []net.IP{net.ParseIP("127.0.0.1")}
		template.ExtKeyUsage = []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth, x509.ExtKeyUsageClientAuth}
	}
	der, err := x509.CreateCertificate(rand.Reader, template, ca, pk, signer)
	if err != nil {
		t.Fatal(err)
	}
	leaf, err := x509.ParseCertificate(der)
	if err != nil {
		t.Fatal(err)
	}
	return tls.Certificate{Certificate: [][]byte{der}, PrivateKey: sk, Leaf: leaf}
}

func TestExtendedConnect(t *testing.T) {
	root := issue(t, 1, nil)
	node, peer := issue(t, 2, &root), issue(t, 3, &root)
	roots := x509.NewCertPool()
	roots.AddCert(root.Leaf)
	cfg, err := ServerTLS(&tls.Config{Certificates: []tls.Certificate{node}, ClientCAs: roots})
	if err != nil {
		t.Fatal(err)
	}
	socket, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer socket.Close()
	// A masked binary WebSocket frame carrying the byte 0x42.
	frame := []byte{0x82, 0x81, 1, 2, 3, 4, 0x43}
	server := &http3.Server{TLSConfig: cfg, Handler: http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		s, e := Accept(w, r, r.URL.Path == "/data")
		if e != nil {
			return
		}
		defer s.Close()
		buf := make([]byte, len(frame))
		if _, e := io.ReadFull(s, buf); e != nil || !bytes.Equal(buf, frame) {
			t.Errorf("frame %x: %v", buf, e)
			return
		}
		_, e = s.Write([]byte{0x82, 1, 0x42})
		if e != nil {
			t.Error(e)
		}
	})}
	done := make(chan struct{})
	go func() { defer close(done); _ = server.Serve(socket) }()
	defer func() { server.Close(); <-done }()
	for _, tc := range []struct {
		name, path     string
		cert, accepted bool
	}{
		{"authenticated data", "/data", true, true}, {"anonymous data", "/data", false, false}, {"anonymous control", "/control", false, true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			ctx, cancel := context.WithTimeout(t.Context(), 5*time.Second)
			defer cancel()
			clientTLS := &tls.Config{RootCAs: roots, NextProtos: []string{http3.NextProtoH3}}
			if tc.cert {
				clientTLS.Certificates = []tls.Certificate{peer}
			}
			address := socket.LocalAddr().String()
			conn, e := quic.DialAddr(ctx, address, clientTLS, nil)
			if e != nil {
				t.Fatal(e)
			}
			defer conn.CloseWithError(0, "")
			client := (&http3.Transport{}).NewClientConn(conn)
			s, _, e := Open(ctx, client, &url.URL{Scheme: "https", Host: address, Path: tc.path}, nil)
			if !tc.accepted {
				if e == nil || !strings.Contains(e.Error(), "HTTP 403") {
					t.Fatalf("expected refusal: %v", e)
				}
				return
			}
			if e != nil {
				t.Fatal(e)
			}
			defer s.Close()
			if _, e = s.Write(frame); e != nil {
				t.Fatal(e)
			}
			var reply [3]byte
			if _, e = io.ReadFull(s, reply[:]); e != nil || reply != [3]byte{0x82, 1, 0x42} {
				t.Fatalf("reply %x: %v", reply, e)
			}
		})
	}
}
