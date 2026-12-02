// Copyright (c) 2019 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "quiche/quic/tools/quic_server_factory.h"

#include <memory>
#include <utility>

#include "quiche/quic/tools/quic_server.h"

namespace quic {

QuicServerFactory::QuicServerFactory(
    std::optional<CongestionControlType> congestion_control_type,
    std::string trace_dir, QuicTraceLevel trace_level)
    : congestion_control_type_(congestion_control_type),
      trace_dir_(std::move(trace_dir)),
      trace_level_(trace_level) {}

std::unique_ptr<quic::QuicSpdyServerBase> QuicServerFactory::CreateServer(
    quic::QuicSimpleServerBackend* backend,
    std::unique_ptr<quic::ProofSource> proof_source,
    const quic::ParsedQuicVersionVector& supported_versions) {
  auto server = std::make_unique<quic::QuicServer>(std::move(proof_source),
                                                   /*proof_verifier=*/nullptr,
                                                   backend, supported_versions);
  server->set_congestion_control_type(congestion_control_type_);
  server->set_trace_output(trace_dir_, trace_level_);
  return server;
}

}  // namespace quic
