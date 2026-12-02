// Copyright (c) 2019 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "quiche/quic/tools/quic_epoll_client_factory.h"

#include <memory>
#include <string>
#include <utility>

#include "absl/strings/str_cat.h"
#include "quiche/quic/core/io/quic_default_event_loop.h"
#include "quiche/quic/core/quic_default_clock.h"
#include "quiche/quic/core/quic_server_id.h"
#include "quiche/quic/core/quic_session.h"
#include "quiche/quic/platform/api/quic_socket_address.h"
#include "quiche/quic/tools/quic_default_client.h"
#include "quiche/quic/tools/quic_name_lookup.h"
#include "quiche/quic/tools/quic_trace_file_writer.h"

namespace quic {

namespace {

class QuicConfiguredClient : public QuicDefaultClient {
 public:
  QuicConfiguredClient(
      QuicSocketAddress server_address, const QuicServerId& server_id,
      const ParsedQuicVersionVector& versions, const QuicConfig& config,
      QuicEventLoop* event_loop, std::unique_ptr<ProofVerifier> verifier,
      std::unique_ptr<SessionCache> session_cache,
      std::optional<CongestionControlType> congestion_control_type,
      std::string trace_output_dir, QuicTraceLevel trace_level)
      : QuicDefaultClient(server_address, server_id, versions, config,
                          event_loop, std::move(verifier),
                          std::move(session_cache)),
        congestion_control_type_(congestion_control_type),
        trace_output_dir_(std::move(trace_output_dir)),
        trace_level_(trace_level) {}

  ~QuicConfiguredClient() override {
    if (trace_writer_ != nullptr && initialized() && connected()) {
      Disconnect();
    }
    FlushTrace();
  }

  std::unique_ptr<QuicSession> CreateQuicClientSession(
      const ParsedQuicVersionVector& supported_versions,
      QuicConnection* connection) override {
    FlushTrace();
    std::unique_ptr<QuicSession> session =
        QuicDefaultClient::CreateQuicClientSession(supported_versions,
                                                   connection);
    if (congestion_control_type_.has_value()) {
      connection->sent_packet_manager().SetSendAlgorithmOverride(
          *congestion_control_type_);
    }
    if (!trace_output_dir_.empty()) {
      trace_writer_ = std::make_unique<QuicTraceFileWriter>(
          connection, trace_output_dir_, trace_level_);
    }
    return session;
  }

 private:
  void FlushTrace() {
    if (trace_writer_ != nullptr) {
      trace_writer_->Flush();
      trace_writer_.reset();
    }
  }

  const std::optional<CongestionControlType> congestion_control_type_;
  const std::string trace_output_dir_;
  const QuicTraceLevel trace_level_;
  std::unique_ptr<QuicTraceFileWriter> trace_writer_;
};

}  // namespace

QuicEpollClientFactory::QuicEpollClientFactory()
    : QuicEpollClientFactory(std::nullopt, {}, QuicTraceLevel::kBasic) {}

QuicEpollClientFactory::QuicEpollClientFactory(
    std::optional<CongestionControlType> congestion_control_type,
    std::string trace_output_dir, QuicTraceLevel trace_level)
    : event_loop_(GetDefaultEventLoop()->Create(QuicDefaultClock::Get())),
      congestion_control_type_(congestion_control_type),
      trace_output_dir_(std::move(trace_output_dir)),
      trace_level_(trace_level) {}

std::unique_ptr<QuicSpdyClientBase> QuicEpollClientFactory::CreateClient(
    std::string host_for_handshake, std::string host_for_lookup,
    int address_family_for_lookup, uint16_t port,
    ParsedQuicVersionVector versions, const QuicConfig& config,
    std::unique_ptr<ProofVerifier> verifier,
    std::unique_ptr<SessionCache> session_cache) {
  QuicSocketAddress addr = tools::LookupAddress(
      address_family_for_lookup, host_for_lookup, absl::StrCat(port));
  if (!addr.IsInitialized()) {
    QUIC_LOG(ERROR) << "Unable to resolve address: " << host_for_lookup;
    return nullptr;
  }
  QuicServerId server_id(host_for_handshake, port);
  if (!congestion_control_type_.has_value() && trace_output_dir_.empty()) {
    return std::make_unique<QuicDefaultClient>(
        addr, server_id, versions, config, event_loop_.get(),
        std::move(verifier), std::move(session_cache));
  }
  return std::make_unique<QuicConfiguredClient>(
      addr, server_id, versions, config, event_loop_.get(), std::move(verifier),
      std::move(session_cache), congestion_control_type_, trace_output_dir_,
      trace_level_);
}

}  // namespace quic
