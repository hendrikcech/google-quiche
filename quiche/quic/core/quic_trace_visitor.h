// Copyright (c) 2018 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef QUICHE_QUIC_CORE_QUIC_TRACE_VISITOR_H_
#define QUICHE_QUIC_CORE_QUIC_TRACE_VISITOR_H_

#include <cstdint>

#include "quic_trace/quic_trace.pb.h"
#include "quiche/common/platform/api/quiche_export.h"
#include "quiche/quic/core/congestion_control/bandwidth_sampler.h"
#include "quiche/quic/core/frames/quic_ack_frame.h"
#include "quiche/quic/core/frames/quic_frame.h"
#include "quiche/quic/core/frames/quic_window_update_frame.h"
#include "quiche/quic/core/quic_bandwidth.h"
#include "quiche/quic/core/quic_connection.h"
#include "quiche/quic/core/quic_packet_number.h"
#include "quiche/quic/core/quic_time.h"
#include "quiche/quic/core/quic_types.h"
#include "quiche/quic/core/quic_versions.h"

namespace quic {

enum class QuicTraceLevel { kBasic, kBbr, kSamples };

// Records a QUIC trace protocol buffer for a QuicConnection.  It's the
// responsibility of the user of this visitor to process or store the resulting
// trace, which can be accessed via trace().
class QUICHE_NO_EXPORT QuicTraceVisitor : public QuicConnectionDebugVisitor {
 public:
  explicit QuicTraceVisitor(const QuicConnection* connection,
                            QuicTraceLevel level = QuicTraceLevel::kBasic);

  void OnPacketSent(QuicPacketNumber packet_number,
                    QuicPacketLength packet_length, bool has_crypto_handshake,
                    TransmissionType transmission_type,
                    EncryptionLevel encryption_level,
                    const QuicFrames& retransmittable_frames,
                    const QuicFrames& nonretransmittable_frames,
                    QuicTime sent_time, uint32_t batch_id) override;

  void OnIncomingAck(QuicPacketNumber ack_packet_number,
                     EncryptionLevel ack_decrypted_level,
                     const QuicAckFrame& ack_frame, QuicTime ack_receive_time,
                     QuicPacketNumber largest_observed, bool rtt_updated,
                     QuicPacketNumber least_unacked_sent_packet) override;

  void OnPacketLoss(QuicPacketNumber lost_packet_number,
                    EncryptionLevel encryption_level,
                    TransmissionType transmission_type,
                    QuicTime detection_time) override;

  void OnWindowUpdateFrame(const QuicWindowUpdateFrame& frame,
                           const QuicTime& receive_time) override;

  void OnSuccessfulVersionNegotiation(
      const ParsedQuicVersion& version) override;

  void OnApplicationLimited() override;

  void OnAdjustNetworkParameters(QuicBandwidth bandwidth, QuicTime::Delta rtt,
                                 QuicByteCount old_cwnd,
                                 QuicByteCount new_cwnd) override;

  void OnSendAlgorithmChanged(CongestionControlType type) override;
  BbrSamplerDiagnostics* GetBbrSamplerDiagnostics() override;
  void OnBbrCongestionEvent(
      const CongestionEvent& event, const AckedPacketVector& acked,
      const LostPacketVector& lost,
      const BbrCongestionEventDiagnostics& diagnostics) override;

  // Returns a mutable pointer to the trace.  The trace is owned by the
  // visitor, but can be moved using Swap() method after the connection is
  // finished.
  quic_trace::Trace* trace() { return &trace_; }

  // Converts QuicTime into a microsecond delta w.r.t. the beginning of the
  // connection.
  uint64_t ConvertTimestampToRecordedFormat(QuicTime timestamp);

  // Returns the current trace timestamp (i.e. number of microseconds since the
  // start of the connection).
  uint64_t NowInRecordedFormat();

  // Populates a quic_trace::TransportState message from the associated
  // connection.
  void PopulateTransportState(quic_trace::TransportState* state);

 private:
  // Populates a quic_trace::Frame message from |frame|.
  void PopulateFrameInfo(const QuicFrame& frame,
                         quic_trace::Frame* frame_record);

  quic_trace::Trace trace_;
  const QuicConnection* connection_;
  const QuicTime start_time_;
  const QuicTraceLevel level_;
  BbrSamplerDiagnostics sampler_diagnostics_;
  uint64_t event_id_ = 0;
  // An ACK's congestion event is processed just before OnIncomingAck.
  quic_trace::Event* pending_ack_event_ = nullptr;
};

}  // namespace quic

#endif  // QUICHE_QUIC_CORE_QUIC_TRACE_VISITOR_H_
