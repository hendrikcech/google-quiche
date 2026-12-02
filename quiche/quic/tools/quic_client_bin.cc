// Copyright (c) 2012 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// A binary wrapper for QuicClient.
// Connects to a host using QUIC, sends a request to the provided URL, and
// displays the response.
//
// Some usage examples:
//
// Standard request/response:
//   quic_client www.google.com
//   quic_client www.google.com --quiet
//   quic_client www.google.com --port=443
//
// Use a specific version:
//   quic_client www.google.com --quic_version=23
//
// Send a POST instead of a GET:
//   quic_client www.google.com --body="this is a POST body"
//
// Append additional headers to the request:
//   quic_client www.google.com --headers="header-a: 1234; header-b: 5678"
//
// Connect to a host different to the URL being requested:
//   quic_client mail.google.com --host=www.google.com
//
// Connect to a specific IP:
//   IP=`dig www.google.com +short | head -1`
//   quic_client www.google.com --host=${IP}
//
// Send repeated requests and change ephemeral port between requests
//   quic_client www.google.com --num_requests=10
//
// Try to connect to a host which does not speak QUIC:
//   quic_client www.example.com
//
// This tool is available as a built binary at:
// /google/data/ro/teams/quic/tools/quic_client
// After submitting changes to this file, you will need to follow the
// instructions at go/quic_client_binary_update

#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "quiche/common/platform/api/quiche_command_line_flags.h"
#include "quiche/common/platform/api/quiche_system_event_loop.h"
#include "quiche/quic/core/quic_trace_visitor.h"
#include "quiche/quic/core/quic_types.h"
#include "quiche/quic/tools/quic_epoll_client_factory.h"
#include "quiche/quic/tools/quic_toy_client.h"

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
  quiche::QuicheSystemEventLoop event_loop("quic_client");
  const char* usage = "Usage: quic_client [options] <url>";

  // All non-flag arguments should be interpreted as URLs to fetch.
  std::vector<std::string> urls =
      quiche::QuicheParseCommandLineFlags(usage, argc, argv);
  if (urls.size() != 1) {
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

  quic::QuicEpollClientFactory factory(
      cc, quiche::GetQuicheCommandLineFlag(FLAGS_trace_dir), *trace_level);
  quic::QuicToyClient client(&factory);
  return client.SendRequestsAndPrintResponses(urls);
}
