// Copyright (c) 2018 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "quiche/quic/core/quic_trace_visitor.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "absl/strings/str_cat.h"
#include "quiche/common/platform/api/quiche_logging.h"
#include "quiche/quic/core/quic_bandwidth.h"
#include "quiche/quic/core/quic_connection_id.h"
#include "quiche/quic/core/quic_constants.h"
#include "quiche/quic/core/quic_interval_set.h"
#include "quiche/quic/core/quic_packet_number.h"
#include "quiche/quic/core/quic_time.h"
#include "quiche/quic/core/quic_types.h"
#include "quiche/quic/platform/api/quic_test.h"
#include "quiche/quic/test_tools/quic_connection_peer.h"
#include "quiche/quic/test_tools/quic_sent_packet_manager_peer.h"
#include "quiche/quic/test_tools/quic_test_utils.h"
#include "quiche/quic/test_tools/simulator/link.h"
#include "quiche/quic/test_tools/simulator/quic_endpoint.h"
#include "quiche/quic/test_tools/simulator/simulator.h"
#include "quiche/quic/test_tools/simulator/switch.h"

namespace quic::test {
namespace {

constexpr QuicByteCount kTransferSize = 1000 * kMaxOutgoingPacketSize;
constexpr QuicByteCount kTestStreamNumber = 3;
constexpr QuicTime::Delta kDelay = QuicTime::Delta::FromMilliseconds(20);
constexpr QuicBandwidth kBandwidth = QuicBandwidth::FromKBitsPerSecond(1000);

// The trace for this test is generated using a simulator transfer.
class QuicTraceVisitorTest : public QuicTest {
 public:
  QuicTraceVisitorTest() {
    QuicConnectionId connection_id = test::TestConnectionId();
    simulator::Simulator simulator;
    simulator::QuicEndpoint client(&simulator, "Client", "Server",
                                   Perspective::IS_CLIENT, connection_id);
    simulator::QuicEndpoint server(&simulator, "Server", "Client",
                                   Perspective::IS_SERVER, connection_id);

    const QuicByteCount kBdp = kBandwidth * (2 * kDelay);

    // Create parameters such that some loss is observed.
    simulator::Switch network_switch(&simulator, "Switch", 8, 0.5 * kBdp);
    simulator::SymmetricLink client_link(&client, network_switch.port(1),
                                         2 * kBandwidth, kDelay);
    simulator::SymmetricLink server_link(&server, network_switch.port(2),
                                         kBandwidth, kDelay);

    QuicTraceVisitor visitor(client.connection());
    client.connection()->set_debug_visitor(&visitor);

    // Transfer about a megabyte worth of data from client to server.
    const QuicTime::Delta kDeadline =
        3 * kBandwidth.TransferTime(kTransferSize);
    client.AddBytesToTransfer(kTransferSize);
    bool simulator_result = simulator.RunUntilOrTimeout(
        [&]() { return server.bytes_received() >= kTransferSize; }, kDeadline);
    QUICHE_CHECK(simulator_result);

    // Save the trace and ensure some loss was observed.
    trace_.Swap(visitor.trace());
    QUICHE_CHECK_NE(0u, client.connection()->GetStats().packets_retransmitted);
    packets_sent_ = client.connection()->GetStats().packets_sent;
  }

  std::vector<quic_trace::Event> AllEventsWithType(
      quic_trace::EventType event_type) {
    std::vector<quic_trace::Event> result;
    for (const auto& event : trace_.events()) {
      if (event.event_type() == event_type) {
        result.push_back(event);
      }
    }
    return result;
  }

 protected:
  quic_trace::Trace trace_;
  QuicPacketCount packets_sent_;
};

TEST_F(QuicTraceVisitorTest, ConnectionId) {
  char expected_cid[] = {0, 0, 0, 0, 0, 0, 0, 42};
  EXPECT_EQ(std::string(expected_cid, sizeof(expected_cid)),
            trace_.destination_connection_id());
}

TEST_F(QuicTraceVisitorTest, Version) {
  std::string version = trace_.protocol_version();
  ASSERT_EQ(4u, version.size());
  // Ensure version isn't all-zeroes.
  EXPECT_TRUE(version[0] != 0 || version[1] != 0 || version[2] != 0 ||
              version[3] != 0);
}

// Check that basic metadata about sent packets is recorded.
TEST_F(QuicTraceVisitorTest, SentPacket) {
  auto sent_packets = AllEventsWithType(quic_trace::PACKET_SENT);
  EXPECT_EQ(packets_sent_, sent_packets.size());
  ASSERT_GT(sent_packets.size(), 0u);

  EXPECT_EQ(sent_packets[0].packet_size(), kDefaultMaxPacketSize);
  EXPECT_EQ(sent_packets[0].packet_number(), 1u);
}

// Ensure that every stream frame that was sent is recorded.
TEST_F(QuicTraceVisitorTest, SentStream) {
  auto sent_packets = AllEventsWithType(quic_trace::PACKET_SENT);

  QuicIntervalSet<QuicStreamOffset> offsets;
  for (const quic_trace::Event& packet : sent_packets) {
    for (const quic_trace::Frame& frame : packet.frames()) {
      if (frame.frame_type() != quic_trace::STREAM) {
        continue;
      }

      const quic_trace::StreamFrameInfo& info = frame.stream_frame_info();
      if (info.stream_id() != kTestStreamNumber) {
        continue;
      }

      ASSERT_GT(info.length(), 0u);
      offsets.Add(info.offset(), info.offset() + info.length());
    }
  }

  ASSERT_EQ(1u, offsets.Size());
  EXPECT_EQ(0u, offsets.begin()->min());
  EXPECT_EQ(kTransferSize, offsets.rbegin()->max());
}

// Ensure that all packets are either acknowledged or lost.
TEST_F(QuicTraceVisitorTest, AckPackets) {
  QuicIntervalSet<QuicPacketNumber> packets;
  for (const quic_trace::Event& packet : trace_.events()) {
    if (packet.event_type() == quic_trace::PACKET_RECEIVED) {
      for (const quic_trace::Frame& frame : packet.frames()) {
        if (frame.frame_type() != quic_trace::ACK) {
          continue;
        }

        const quic_trace::AckInfo& info = frame.ack_info();
        for (const auto& block : info.acked_packets()) {
          packets.Add(QuicPacketNumber(block.first_packet()),
                      QuicPacketNumber(block.last_packet()) + 1);
        }
      }
    }
    if (packet.event_type() == quic_trace::PACKET_LOST) {
      packets.Add(QuicPacketNumber(packet.packet_number()),
                  QuicPacketNumber(packet.packet_number()) + 1);
    }
  }

  ASSERT_EQ(1u, packets.Size());
  EXPECT_EQ(QuicPacketNumber(1u), packets.begin()->min());
  // We leave some room (20 packets) for the packets which did not receive
  // conclusive status at the end of simulation.
  EXPECT_GT(packets.rbegin()->max(), QuicPacketNumber(packets_sent_ - 20));
}

TEST_F(QuicTraceVisitorTest, TransportState) {
  auto acks = AllEventsWithType(quic_trace::PACKET_RECEIVED);
  ASSERT_EQ(1, acks[0].frames_size());
  ASSERT_EQ(quic_trace::ACK, acks[0].frames(0).frame_type());

  // Check that min-RTT at the end is a reasonable approximation.
  EXPECT_LE((4 * kDelay).ToMicroseconds() * 1.,
            acks.rbegin()->transport_state().min_rtt_us());
  EXPECT_GE((4 * kDelay).ToMicroseconds() * 1.25,
            acks.rbegin()->transport_state().min_rtt_us());

  float trace_bandwidth_bps =
      acks.rbegin()->transport_state().bandwidth_estimate_bps();
  float actual_bandwidth_bps = kBandwidth.ToBitsPerSecond();
  EXPECT_APPROX_EQ(actual_bandwidth_bps, trace_bandwidth_bps, 0.2);
}

TEST_F(QuicTraceVisitorTest, EncryptionLevels) {
  for (const auto& event : trace_.events()) {
    switch (event.event_type()) {
      case quic_trace::PACKET_SENT:
      case quic_trace::PACKET_RECEIVED:
      case quic_trace::PACKET_LOST:
        ASSERT_TRUE(event.has_encryption_level());
        ASSERT_NE(event.encryption_level(), quic_trace::ENCRYPTION_UNKNOWN);
        break;

      default:
        break;
    }
  }
}

quic_trace::Trace RunBbrTrace(CongestionControlType type,
                              QuicTraceLevel level) {
  SimpleRandom random;
  simulator::Simulator simulator(&random);
  const QuicConnectionId id = TestConnectionId();
  simulator::QuicEndpoint client(&simulator, "Client", "Server",
                                 Perspective::IS_CLIENT, id);
  simulator::QuicEndpoint server(&simulator, "Server", "Client",
                                 Perspective::IS_SERVER, id);
  simulator::SymmetricLink link(&client, &server, kBandwidth, kDelay);
  QuicConnectionPeer::GetSentPacketManager(client.connection())
      ->SetSendAlgorithm(type);
  QuicTraceVisitor visitor(client.connection(), level);
  client.connection()->set_debug_visitor(&visitor);
  client.AddBytesToTransfer(kTransferSize);
  EXPECT_TRUE(simulator.RunUntilOrTimeout(
      [&] { return server.bytes_received() == kTransferSize; },
      3 * kBandwidth.TransferTime(kTransferSize)));
  simulator.RunFor(QuicTime::Delta::FromMilliseconds(500));

  // Exercise an application-limited sample below the bulk bandwidth estimate.
  client.AddBytesToTransfer(1);
  simulator.RunFor(QuicTime::Delta::FromMilliseconds(500));
  EXPECT_EQ(server.bytes_received(), kTransferSize + 1);
  client.connection()->set_debug_visitor(nullptr);
  quic_trace::Trace trace;
  trace.Swap(visitor.trace());
  return trace;
}

TEST(QuicTraceBbrTest, SamplesDoNotChangeCongestionControl) {
  for (auto type : {kBBR, kBBRv2, kBBRv3}) {
    SCOPED_TRACE(CongestionControlTypeToString(type));
    const auto basic = RunBbrTrace(type, QuicTraceLevel::kBasic);
    auto detailed = RunBbrTrace(type, QuicTraceLevel::kSamples);
    ASSERT_EQ(basic.events_size(), detailed.events_size());
    uint64_t event_id = 0;
    bool saw_multiple_samples = false;
    bool rejected_app_limited_sample = false;
    for (auto& event : *detailed.mutable_events()) {
      if (event.event_type() != quic_trace::PACKET_RECEIVED ||
          !event.transport_state().has_congestion_control_state()) {
        continue;
      }
      const auto& json = event.transport_state().congestion_control_state();
      EXPECT_THAT(json, testing::HasSubstr(
                            absl::StrCat("\"event_id\":", ++event_id, ",")));
      EXPECT_THAT(json, testing::HasSubstr("\"trigger\":\"ack\""));
      ASSERT_EQ(event.frames_size(), 1);
      EXPECT_EQ(event.frames(0).frame_type(), quic_trace::ACK);
      const auto first = json.find("\"pn\":");
      if (first != std::string::npos) {
        saw_multiple_samples |=
            json.find("\"pn\":", first + 1) != std::string::npos;
      }
      rejected_app_limited_sample |=
          json.find("\"max_sample_app_limited\":true") != std::string::npos &&
          json.find("\"bandwidth_filter_admitted\":false") != std::string::npos;
      event.mutable_transport_state()->clear_congestion_control_state();
    }
    EXPECT_GT(event_id, 0u);
    EXPECT_TRUE(saw_multiple_samples);
    EXPECT_TRUE(rejected_app_limited_sample);
    EXPECT_EQ(basic.SerializeAsString(), detailed.SerializeAsString());
  }
}

TEST(QuicTraceBbrTest, TimerLossGetsItsOwnPostUpdateState) {
  using testing::_;
  using testing::Return;

  testing::NiceMock<MockLossAlgorithm> loss;
  ON_CALL(loss, GetLossTimeout()).WillByDefault(Return(QuicTime::Zero()));
  simulator::Simulator simulator;
  const QuicConnectionId id = TestConnectionId();
  simulator::QuicEndpoint client(&simulator, "Client", "Server",
                                 Perspective::IS_CLIENT, id);
  simulator::QuicEndpoint server(&simulator, "Server", "Client",
                                 Perspective::IS_SERVER, id);
  simulator::SymmetricLink link(&client, &server, kBandwidth, kDelay);
  auto* manager = QuicConnectionPeer::GetSentPacketManager(client.connection());
  manager->SetSendAlgorithm(kBBR);
  QuicSentPacketManagerPeer::SetLossAlgorithm(manager, &loss);
  QuicTraceVisitor visitor(client.connection(), QuicTraceLevel::kSamples);
  client.connection()->set_debug_visitor(&visitor);

  // Acknowledge one short flight via the sent-packet manager so the test
  // controls the ACK packet number independently of any received header.
  client.AddBytesToTransfer(10);
  simulator.RunFor(QuicTime::Delta::FromMilliseconds(1));
  const auto now = simulator.GetClock()->Now();
  manager->OnAckFrameStart(QuicPacketNumber(1), QuicTime::Delta::Zero(), now);
  manager->OnAckRange(QuicPacketNumber(1), QuicPacketNumber(2));
  ASSERT_EQ(manager->OnAckFrameEnd(now, QuicPacketNumber(77),
                                   ENCRYPTION_FORWARD_SECURE, std::nullopt),
            PACKETS_NEWLY_ACKED);
  const auto& ack = visitor.trace()->events(visitor.trace()->events_size() - 1);
  EXPECT_EQ(ack.packet_number(), 77u);
  EXPECT_THAT(ack.transport_state().congestion_control_state(),
              testing::HasSubstr("\"pn\":1"));

  manager->OnAckFrameStart(QuicPacketNumber(1), QuicTime::Delta::Zero(), now);
  manager->OnAckRange(QuicPacketNumber(1), QuicPacketNumber(2));
  EXPECT_EQ(manager->OnAckFrameEnd(now, QuicPacketNumber(78),
                                   ENCRYPTION_FORWARD_SECURE, std::nullopt),
            NO_PACKETS_NEWLY_ACKED);
  const auto& duplicate =
      visitor.trace()->events(visitor.trace()->events_size() - 1);
  EXPECT_EQ(duplicate.packet_number(), 78u);
  EXPECT_FALSE(duplicate.transport_state().has_congestion_control_state());

  client.AddBytesToTransfer(10);
  simulator.RunFor(QuicTime::Delta::FromMilliseconds(1));
  const QuicByteCount lost_bytes = manager->GetBytesInFlight();
  ASSERT_GT(lost_bytes, 0u);
  ON_CALL(loss, GetLossTimeout()).WillByDefault(Return(now));
  EXPECT_CALL(loss, DetectLosses(_, _, _, _, _, _))
      .WillOnce(testing::WithArg<5>([lost_bytes](LostPacketVector* lost) {
        lost->emplace_back(QuicPacketNumber(2), lost_bytes);
        return LossDetectionInterface::DetectionStats();
      }));
  EXPECT_EQ(manager->OnRetransmissionTimeout(),
            QuicSentPacketManager::LOSS_MODE);
  const auto& timer =
      visitor.trace()->events(visitor.trace()->events_size() - 1);
  EXPECT_EQ(timer.event_type(), quic_trace::UNKNOWN_EVENT);
  EXPECT_FALSE(timer.has_packet_number());
  EXPECT_EQ(timer.transport_state().in_flight_bytes(), 0u);
  EXPECT_EQ(timer.transport_state().cwnd_bytes(),
            manager->GetCongestionWindowInBytes());
  const auto& json = timer.transport_state().congestion_control_state();
  EXPECT_THAT(json, testing::HasSubstr("\"event_id\":2"));
  EXPECT_THAT(json, testing::HasSubstr("\"trigger\":\"loss_timer\""));
  EXPECT_THAT(json, testing::HasSubstr("\"lost_packets\":1"));
  EXPECT_THAT(json, testing::HasSubstr("\"samples\":[]"));
  client.connection()->set_debug_visitor(nullptr);
}

}  // namespace
}  // namespace quic::test
