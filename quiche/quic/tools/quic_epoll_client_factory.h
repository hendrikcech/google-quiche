// Copyright (c) 2019 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef QUICHE_QUIC_TOOLS_QUIC_EPOLL_CLIENT_FACTORY_H_
#define QUICHE_QUIC_TOOLS_QUIC_EPOLL_CLIENT_FACTORY_H_

#include <memory>
#include <optional>
#include <string>

#include "quiche/quic/core/io/quic_event_loop.h"
#include "quiche/quic/core/quic_trace_visitor.h"
#include "quiche/quic/core/quic_types.h"
#include "quiche/quic/tools/quic_client_factory.h"

namespace quic {

// Factory creating QuicClient instances.
class QuicEpollClientFactory : public ClientFactoryInterface {
 public:
  QuicEpollClientFactory();
  QuicEpollClientFactory(
      std::optional<CongestionControlType> congestion_control_type,
      std::string trace_output_dir, QuicTraceLevel trace_level);

  std::unique_ptr<QuicSpdyClientBase> CreateClient(
      std::string host_for_handshake, std::string host_for_lookup,
      int address_family_for_lookup, uint16_t port,
      ParsedQuicVersionVector versions, const QuicConfig& config,
      std::unique_ptr<ProofVerifier> verifier,
      std::unique_ptr<SessionCache> session_cache) override;

 private:
  std::unique_ptr<QuicEventLoop> event_loop_;
  std::optional<CongestionControlType> congestion_control_type_;
  std::string trace_output_dir_;
  QuicTraceLevel trace_level_ = QuicTraceLevel::kBasic;
};

}  // namespace quic

#endif  // QUICHE_QUIC_TOOLS_QUIC_EPOLL_CLIENT_FACTORY_H_
