// Copyright (c) 2019 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef QUICHE_QUIC_TOOLS_QUIC_SERVER_FACTORY_H_
#define QUICHE_QUIC_TOOLS_QUIC_SERVER_FACTORY_H_

#include <optional>
#include <string>

#include "quiche/quic/core/quic_trace_visitor.h"
#include "quiche/quic/core/quic_types.h"
#include "quiche/quic/tools/quic_toy_server.h"

namespace quic {

// Factory creating QuicServer instances.
class QuicServerFactory : public QuicToyServer::ServerFactory {
 public:
  QuicServerFactory(std::optional<CongestionControlType>
                        congestion_control_type = std::nullopt,
                    std::string trace_dir = {},
                    QuicTraceLevel trace_level = QuicTraceLevel::kBasic);

  std::unique_ptr<QuicSpdyServerBase> CreateServer(
      QuicSimpleServerBackend* backend,
      std::unique_ptr<ProofSource> proof_source,
      const quic::ParsedQuicVersionVector& supported_versions) override;

 private:
  const std::optional<CongestionControlType> congestion_control_type_;
  const std::string trace_dir_;
  const QuicTraceLevel trace_level_;
};

}  // namespace quic

#endif  // QUICHE_QUIC_TOOLS_QUIC_SERVER_FACTORY_H_
