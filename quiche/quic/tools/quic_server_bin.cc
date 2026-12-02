// Copyright 2014 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// A binary wrapper for QuicServer.  It listens forever on --port
// (default 6121) until it's killed or ctrl-cd to death.

#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "quiche/common/platform/api/quiche_command_line_flags.h"
#include "quiche/common/platform/api/quiche_system_event_loop.h"
#include "quiche/quic/core/quic_trace_visitor.h"
#include "quiche/quic/core/quic_types.h"
#include "quiche/quic/tools/quic_server_factory.h"
#include "quiche/quic/tools/quic_toy_server.h"

DEFINE_QUICHE_COMMAND_LINE_FLAG(
    std::string, cc, "",
    "Congestion controller: bbr1, bbr2, bbr3, or cubic. If omitted, use the "
    "default.");

DEFINE_QUICHE_COMMAND_LINE_FLAG(
    std::string, trace_dir, "",
    "If set, write one binary QUIC trace protobuf per connection to this "
    "existing directory.");

DEFINE_QUICHE_COMMAND_LINE_FLAG(
    std::string, trace_level, "basic",
    "QUIC trace detail level: basic, bbr, or samples.");

namespace {

std::optional<quic::CongestionControlType> ParseCongestionControlType(
    const std::string& value) {
  if (value == "bbr1") {
    return quic::kBBR;
  }
  if (value == "bbr2") {
    return quic::kBBRv2;
  }
  if (value == "bbr3") {
    return quic::kBBRv3;
  }
  if (value == "cubic") {
    return quic::kCubicBytes;
  }
  return std::nullopt;
}

std::optional<quic::QuicTraceLevel> ParseTraceLevel(const std::string& value) {
  if (value == "basic") {
    return quic::QuicTraceLevel::kBasic;
  }
  if (value == "bbr") {
    return quic::QuicTraceLevel::kBbr;
  }
  if (value == "samples") {
    return quic::QuicTraceLevel::kSamples;
  }
  return std::nullopt;
}

}  // namespace

int main(int argc, char* argv[]) {
  quiche::QuicheSystemEventLoop event_loop("quic_server");
  const char* usage = "Usage: quic_server [options]";
  std::vector<std::string> non_option_args =
      quiche::QuicheParseCommandLineFlags(usage, argc, argv);
  if (!non_option_args.empty()) {
    quiche::QuichePrintCommandLineFlagHelp(usage);
    exit(0);
  }

  const std::string cc_value = quiche::GetQuicheCommandLineFlag(FLAGS_cc);
  const std::optional<quic::CongestionControlType> cc =
      cc_value.empty() ? std::nullopt : ParseCongestionControlType(cc_value);
  if (!cc_value.empty() && !cc.has_value()) {
    std::cerr << "Invalid --cc value: " << cc_value << std::endl;
    return 1;
  }

  const std::string trace_level_value =
      quiche::GetQuicheCommandLineFlag(FLAGS_trace_level);
  const std::optional<quic::QuicTraceLevel> trace_level =
      ParseTraceLevel(trace_level_value);
  if (!trace_level.has_value()) {
    std::cerr << "Invalid --trace_level value: " << trace_level_value
              << std::endl;
    return 1;
  }

  quic::QuicToyServer::MemoryCacheBackendFactory backend_factory;
  quic::QuicServerFactory server_factory(
      cc, quiche::GetQuicheCommandLineFlag(FLAGS_trace_dir), *trace_level);
  quic::QuicToyServer server(&backend_factory, &server_factory);
  return server.Start();
}
