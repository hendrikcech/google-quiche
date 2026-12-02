// Copyright (c) 2018 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "quiche/quic/core/quic_trace_visitor.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>

#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "quiche/common/quiche_endian.h"
#include "quiche/quic/core/congestion_control/bbr2_sender.h"
#include "quiche/quic/core/congestion_control/bbr3_sender.h"
#include "quiche/quic/core/congestion_control/bbr_sender.h"
#include "quiche/quic/core/congestion_control/send_algorithm_interface.h"
#include "quiche/quic/core/quic_types.h"
#include "quiche/quic/core/quic_utils.h"

namespace quic {

namespace {

absl::string_view ControllerName(CongestionControlType type) {
  switch (type) {
    case kBBR:
      return "bbr1";
    case kBBRv2:
      return "bbr2";
    case kBBRv3:
      return "bbr3";
    case kCubicBytes:
      return "cubic";
    case kRenoBytes:
      return "reno";
    case kPCC:
      return "pcc";
    case kGoogCC:
      return "googcc";
    case kPragueCubic:
      return "prague_cubic";
  }
  return "unknown";
}

// Trace JSON contains only numbers, booleans and fixed enum labels. Write it
// directly into the protobuf string without building an intermediate tree.
class JsonObject {
 public:
  explicit JsonObject(std::string* out) : out_(out) { out_->push_back('{'); }
  ~JsonObject() { out_->push_back('}'); }
  JsonObject(const JsonObject&) = delete;
  JsonObject& operator=(const JsonObject&) = delete;

  std::string* Key(absl::string_view key) {
    if (!first_) {
      out_->push_back(',');
    }
    first_ = false;
    absl::StrAppend(out_, "\"", key, "\":");
    return out_;
  }

  void Field(absl::string_view key, absl::string_view label) {
    absl::StrAppend(Key(key), "\"", label, "\"");
  }
  void Field(absl::string_view key, const char* label) {
    Field(key, absl::string_view(label));
  }
  void Field(absl::string_view key, bool value) {
    Key(key)->append(value ? "true" : "false");
  }
  template <typename T>
    requires std::is_integral_v<T>
  void Field(absl::string_view key, T value) {
    absl::StrAppend(Key(key), value);
  }
  void Field(absl::string_view key, double value) {
    if (std::isfinite(value)) {
      absl::StrAppend(Key(key), absl::StrFormat("%.17g", value));
    } else {
      Field(key, std::nullopt);
    }
  }
  void Field(absl::string_view key, std::nullopt_t) {
    Key(key)->append("null");
  }
  template <typename T>
  void Field(absl::string_view key, std::optional<T> value) {
    if (value.has_value()) {
      Field(key, *value);
    } else {
      Field(key, std::nullopt);
    }
  }
  void Field(absl::string_view key, QuicBandwidth value) {
    if (value.IsInfinite()) {
      Field(key, std::nullopt);
    } else {
      Field(key, value.ToBitsPerSecond());
    }
  }
  void Field(absl::string_view key, QuicTime::Delta value) {
    if (value.IsInfinite()) {
      Field(key, std::nullopt);
    } else {
      Field(key, value.ToMicroseconds());
    }
  }
  void Field(absl::string_view key, QuicTime value) {
    if (value.IsInitialized()) {
      Field(key, value.ToDebuggingValue());
    } else {
      Field(key, std::nullopt);
    }
  }
  void Field(absl::string_view key, QuicReceiveTime value) {
    Field(key, value.ToDebuggingValue());
  }
  void Field(absl::string_view key, QuicPacketNumber value) {
    if (value.IsInitialized()) {
      Field(key, value.ToUint64());
    } else {
      Field(key, std::nullopt);
    }
  }

 private:
  std::string* const out_;
  bool first_ = true;
};

const char* RecoveryStateName(BbrSender::RecoveryState state) {
  switch (state) {
    case BbrSender::NOT_IN_RECOVERY:
      return "NOT_IN_RECOVERY";
    case BbrSender::CONSERVATION:
      return "CONSERVATION";
    case BbrSender::GROWTH:
      return "GROWTH";
  }
  return "unknown";
}

template <typename Mode>
const char* BbrModeName(Mode mode) {
  switch (mode) {
    case Mode::STARTUP:
      return "STARTUP";
    case Mode::DRAIN:
      return "DRAIN";
    case Mode::PROBE_BW:
      return "PROBE_BW";
    case Mode::PROBE_RTT:
      return "PROBE_RTT";
  }
  return "unknown";
}

QuicByteCount WriteBbrState(JsonObject& event, const BbrSender::DebugState& s) {
  JsonObject bbr(event.Key("bbr"));
  bbr.Field("mode", BbrModeName(s.mode));
  if (s.mode == BbrSender::PROBE_BW) {
    bbr.Field("gain_cycle_index", s.gain_cycle_index);
  }
  bbr.Field("round", s.round_trip_count);
  bbr.Field("max_bandwidth_bps", s.max_bandwidth);
  bbr.Field("min_rtt_us",
            s.min_rtt.IsZero() ? std::nullopt : std::optional(s.min_rtt));
  bbr.Field("min_rtt_timestamp_us", s.min_rtt_timestamp);
  bbr.Field("pacing_gain", s.pacing_gain);
  bbr.Field("cwnd_gain", s.cwnd_gain);
  bbr.Field("bdp_bytes", s.bdp);
  bbr.Field("full_bandwidth_reached", s.is_at_full_bandwidth);
  bbr.Field("startup_bandwidth_baseline_bps", s.bandwidth_at_last_round);
  bbr.Field("startup_rounds_without_growth", s.rounds_without_bandwidth_gain);
  bbr.Field("recovery_state", RecoveryStateName(s.recovery_state));
  bbr.Field("recovery_window_bytes",
            s.recovery_state != BbrSender::NOT_IN_RECOVERY
                ? std::optional(s.recovery_window)
                : std::nullopt);
  bbr.Field("end_of_app_limited_phase_pn", s.end_of_app_limited_phase);
  bbr.Field("ack_aggregation_during_startup", s.ack_aggregation_during_startup);
  bbr.Field("expire_ack_aggregation_in_startup",
            s.expire_ack_aggregation_in_startup);
  return s.max_ack_height;
}

QuicByteCount WriteBbrState(JsonObject& event, const Bbr2DebugState& s) {
  JsonObject bbr(event.Key("bbr"));
  bbr.Field("mode", BbrModeName(s.mode));
  if (s.mode == Bbr2Mode::PROBE_BW) {
    bbr.Field("phase", ProbePhaseToString(s.probe_bw.phase));
  }
  bbr.Field("round", s.round_trip_count);
  bbr.Field("bandwidth_hi_bps", s.bandwidth_hi);
  bbr.Field("bandwidth_lo_bps", s.bandwidth_lo);
  const auto unlimited = std::numeric_limits<QuicByteCount>::max();
  bbr.Field("inflight_hi_bytes", s.inflight_hi == unlimited
                                     ? std::nullopt
                                     : std::optional(s.inflight_hi));
  bbr.Field("inflight_lo_bytes", s.inflight_lo == unlimited
                                     ? std::nullopt
                                     : std::optional(s.inflight_lo));
  bbr.Field("min_rtt_us", s.min_rtt);
  bbr.Field("min_rtt_timestamp_us", s.min_rtt_timestamp);
  bbr.Field("pacing_gain", s.pacing_gain);
  bbr.Field("cwnd_gain", s.cwnd_gain);
  bbr.Field("bdp_bytes", s.bdp);
  bbr.Field("full_bandwidth_reached", s.startup.full_bandwidth_reached);
  bbr.Field("startup_bandwidth_baseline_bps",
            s.startup.full_bandwidth_baseline);
  bbr.Field("startup_rounds_without_growth",
            s.startup.round_trips_without_bandwidth_growth);
  bbr.Field("end_of_app_limited_phase_pn", s.end_of_app_limited_phase);
  return s.max_ack_height;
}

const char* SampleInvalidReason(BandwidthSampleDiagnostic::Status status) {
  using Status = BandwidthSampleDiagnostic::Status;
  switch (status) {
    case Status::kValid:
      break;
    case Status::kSpuriousLoss:
      return "spurious_loss";
    case Status::kUntrackedPacket:
      return "untracked_packet";
    case Status::kNoPreviousAck:
      return "no_previous_ack";
    case Status::kAckTimeNotIncreasing:
      return "ack_time_not_increasing";
    case Status::kAckBeforeSentTime:
      return "ack_before_sent_time";
  }
  return "unknown";
}

void WriteSample(std::string* out, const BandwidthSampleDiagnostic& s) {
  JsonObject sample(out);
  using Status = BandwidthSampleDiagnostic::Status;
  const bool valid = s.status == Status::kValid;
  sample.Field("pn", s.packet_number);
  sample.Field("valid", valid);
  if (!valid) {
    sample.Field("invalid_reason", SampleInvalidReason(s.status));
  }
  const bool tracked = s.sent_time.IsInitialized();
  const bool has_a0 = tracked && s.status != Status::kNoPreviousAck;
  const bool has_ack_rate = valid || s.status == Status::kAckBeforeSentTime;
  sample.Field("send_rate_bps", s.send_rate);
  sample.Field("ack_rate_bps",
               has_ack_rate ? std::optional(s.ack_rate) : std::nullopt);
  sample.Field("recv_rate_bps", s.receiver_rate);
  sample.Field("sample_bps", valid ? std::optional(s.bandwidth) : std::nullopt);
  sample.Field("send_interval_us", s.send_interval.IsZero()
                                       ? std::nullopt
                                       : std::optional(s.send_interval));
  sample.Field("ack_interval_us",
               has_ack_rate ? std::optional(s.ack_interval) : std::nullopt);
  sample.Field("recv_interval_us", s.receiver_rate_available
                                       ? std::optional(s.receiver_interval)
                                       : std::nullopt);
  sample.Field("sent_bytes_delta", s.send_interval.IsZero()
                                       ? std::nullopt
                                       : std::optional(s.send_bytes_delta));
  sample.Field("acked_bytes_delta",
               has_ack_rate ? std::optional(s.ack_bytes_delta) : std::nullopt);
  sample.Field("recv_bytes_delta", s.receiver_rate_available
                                       ? std::optional(s.receiver_bytes_delta)
                                       : std::nullopt);
  sample.Field("rtt_us", valid ? std::optional(s.rtt) : std::nullopt);
  sample.Field("app_limited",
               tracked ? std::optional(s.is_app_limited) : std::nullopt);
  if (has_a0) {
    sample.Field("a0_selection",
                 s.a0_from_candidate ? "epoch_candidate" : "send_state");
  }
  sample.Field("receiver_clamp_available", s.receiver_rate_available);
  sample.Field("receiver_clamp_applied", s.receiver_rate_applied);
  sample.Field("sent_time_us", s.sent_time);
  sample.Field("ack_time_us", s.ack_time);
  sample.Field("previous_acked_sent_time_us", s.previous_acked_sent_time);
  sample.Field("previous_acked_time_us", s.previous_acked_time);
  sample.Field("a0_ack_time_us", s.a0_ack_time);
  sample.Field("recv_time_us", s.receive_time);
  sample.Field("previous_acked_recv_time_us", s.previous_acked_receive_time);
  sample.Field("a0_recv_time_us", s.a0_receive_time);
  if (tracked) {
    sample.Field("total_sent_at_send_bytes", s.total_bytes_sent_at_send);
    sample.Field("total_sent_at_previous_ack_bytes",
                 s.total_bytes_sent_at_previous_ack);
    sample.Field("total_acked_at_send_bytes", s.total_bytes_acked_at_send);
    sample.Field("total_acked_at_ack_bytes", s.total_bytes_acked_at_ack);
  }
  if (has_a0) {
    sample.Field("total_acked_at_a0_bytes", s.total_bytes_acked_at_a0);
  }
}

const char* EpochResetReason(AckAggregationDiagnostic::ResetReason reason) {
  using Reason = AckAggregationDiagnostic::ResetReason;
  switch (reason) {
    case Reason::kNone:
      return "none";
    case Reason::kInitialEpoch:
      return "initialization";
    case Reason::kFullRound:
      return "forced_round";
    case Reason::kBelowThreshold:
      return "rate_threshold";
  }
  return "unknown";
}

void WriteAckAggregation(JsonObject& json,
                         const BbrCongestionEventDiagnostics& diagnostics,
                         QuicByteCount max_ack_height) {
  const auto& a = diagnostics.sampler->ack_aggregation;
  JsonObject aggregation(json.Key("ack_aggregation"));
  aggregation.Field("updated", a.tracker_updated);
  aggregation.Field("loss_only", a.loss_only_event);
  aggregation.Field("zero_newly_acked_bytes", a.zero_newly_acked_bytes);
  aggregation.Field("extra_acked_bytes", a.extra_acked);
  aggregation.Field("max_ack_height_bytes", max_ack_height);
  aggregation.Field("max_ack_height_before_update_bytes",
                    a.max_ack_height_before);
  aggregation.Field("max_ack_height_after_update_bytes",
                    a.max_ack_height_after);
  aggregation.Field("epoch_id", a.epoch_id);
  aggregation.Field("epoch_start_time_us", a.epoch_start_time_after);
  aggregation.Field("epoch_duration_us",
                    a.epoch_start_time_after.IsInitialized()
                        ? std::optional(a.epoch_duration_after)
                        : std::nullopt);
  aggregation.Field("epoch_bytes", a.epoch_bytes_after);
  aggregation.Field("newly_acked_bytes", a.newly_acked_bytes);
  aggregation.Field("expected_bytes",
                    a.expected_bytes_acked_computed && !a.epoch_reset
                        ? std::optional(a.expected_bytes_acked)
                        : std::nullopt);
  aggregation.Field("bandwidth_bps", a.tracker_updated
                                         ? std::optional(a.bandwidth_estimate)
                                         : std::nullopt);
  aggregation.Field("aggregation_threshold", a.bandwidth_threshold);
  aggregation.Field("new_epoch", a.epoch_reset);
  aggregation.Field("epoch_reset_reason", EpochResetReason(a.reset_reason));
  aggregation.Field("is_new_max_bandwidth", a.is_new_max_bandwidth);
  aggregation.Field("filter_recalculation_enabled",
                    a.filter_recalculation_enabled);
  aggregation.Field("filter_recalculated", a.filter_recalculated);
  aggregation.Field("filter_reset", a.filter_reset);
  aggregation.Field("filter_reset_after_update",
                    diagnostics.ack_height_filter_reset_after_update);
  aggregation.Field("filter_window_rounds", a.filter_window_length);
  aggregation.Field("start_new_epoch_after_full_round",
                    a.start_new_epoch_after_full_round);
  aggregation.Field(
      "limit_by_send_rate",
      diagnostics.sampler->limit_max_ack_height_tracker_by_send_rate);
  aggregation.Field("overestimate_avoidance_enabled",
                    diagnostics.sampler->overestimate_avoidance_enabled);
  if (a.tracker_updated) {
    aggregation.Field("prior_epoch_bytes", a.epoch_bytes_before);
    aggregation.Field("last_sent_before_epoch_pn",
                      a.last_sent_packet_before_epoch);
    aggregation.Field("last_acked_pn", a.last_acked_packet);
  }
  if (a.epoch_reset) {
    aggregation.Field("pre_reset_epoch_id", a.epoch_id_before);
    aggregation.Field("pre_reset_epoch_start_us", a.epoch_start_time_before);
    aggregation.Field("pre_reset_epoch_duration_us",
                      a.epoch_start_time_before.IsInitialized()
                          ? std::optional(a.epoch_duration_before)
                          : std::nullopt);
    aggregation.Field("pre_reset_expected_bytes",
                      a.expected_bytes_acked_computed
                          ? std::optional(a.expected_bytes_acked)
                          : std::nullopt);
  }
}

}  // namespace

quic_trace::EncryptionLevel EncryptionLevelToProto(EncryptionLevel level) {
  switch (level) {
    case ENCRYPTION_INITIAL:
      return quic_trace::ENCRYPTION_INITIAL;
    case ENCRYPTION_HANDSHAKE:
      return quic_trace::ENCRYPTION_HANDSHAKE;
    case ENCRYPTION_ZERO_RTT:
      return quic_trace::ENCRYPTION_0RTT;
    case ENCRYPTION_FORWARD_SECURE:
      return quic_trace::ENCRYPTION_1RTT;
    case NUM_ENCRYPTION_LEVELS:
      QUIC_BUG(EncryptionLevelToProto.Invalid)
          << "Invalid encryption level specified";
      return quic_trace::ENCRYPTION_UNKNOWN;
  }
  QUIC_BUG(EncryptionLevelToProto.Unknown)
      << "Unknown encryption level specified " << static_cast<int>(level);
  return quic_trace::ENCRYPTION_UNKNOWN;
}

QuicTraceVisitor::QuicTraceVisitor(const QuicConnection* connection,
                                   QuicTraceLevel level)
    : connection_(connection),
      start_time_(connection_->clock()->ApproximateNow()),
      level_(level) {
  std::string binary_connection_id(connection->connection_id().data(),
                                   connection->connection_id().length());
  // We assume that the connection ID in gQUIC is equivalent to the
  // server-chosen client-selected ID.
  switch (connection->perspective()) {
    case Perspective::IS_CLIENT:
      trace_.set_destination_connection_id(binary_connection_id);
      break;
    case Perspective::IS_SERVER:
      trace_.set_source_connection_id(binary_connection_id);
      break;
  }
  OnSendAlgorithmChanged(connection->sent_packet_manager()
                             .GetSendAlgorithm()
                             ->GetCongestionControlType());
  sampler_diagnostics_.collect_sample_details =
      level == QuicTraceLevel::kSamples;
}

void QuicTraceVisitor::OnPacketSent(
    QuicPacketNumber packet_number, QuicPacketLength packet_length,
    bool /*has_crypto_handshake*/, TransmissionType /*transmission_type*/,
    EncryptionLevel encryption_level, const QuicFrames& retransmittable_frames,
    const QuicFrames& /*nonretransmittable_frames*/, QuicTime sent_time,
    uint32_t /*batch_id*/) {
  quic_trace::Event* event = trace_.add_events();
  event->set_event_type(quic_trace::PACKET_SENT);
  event->set_time_us(ConvertTimestampToRecordedFormat(sent_time));
  event->set_packet_number(packet_number.ToUint64());
  event->set_packet_size(packet_length);
  event->set_encryption_level(EncryptionLevelToProto(encryption_level));

  for (const QuicFrame& frame : retransmittable_frames) {
    switch (frame.type) {
      case STREAM_FRAME:
      case RST_STREAM_FRAME:
      case CONNECTION_CLOSE_FRAME:
      case WINDOW_UPDATE_FRAME:
      case BLOCKED_FRAME:
      case PING_FRAME:
      case HANDSHAKE_DONE_FRAME:
      case ACK_FREQUENCY_FRAME:
        PopulateFrameInfo(frame, event->add_frames());
        break;

      case PADDING_FRAME:
      case MTU_DISCOVERY_FRAME:
      case STOP_WAITING_FRAME:
      case ACK_FRAME:
      case IMMEDIATE_ACK_FRAME:
        QUIC_BUG(quic_bug_12732_1)
            << "Frames of type are not retransmittable and are not supposed "
               "to be in retransmittable_frames";
        break;

      // New IETF frames, not used in current gQUIC version.
      case NEW_CONNECTION_ID_FRAME:
      case RETIRE_CONNECTION_ID_FRAME:
      case MAX_STREAMS_FRAME:
      case STREAMS_BLOCKED_FRAME:
      case PATH_RESPONSE_FRAME:
      case PATH_CHALLENGE_FRAME:
      case STOP_SENDING_FRAME:
      case DATAGRAM_FRAME:
      case CRYPTO_FRAME:
      case NEW_TOKEN_FRAME:
      case RESET_STREAM_AT_FRAME:
        break;

      // Ignore gQUIC-specific frames.
      case GOAWAY_FRAME:
        break;

      case NUM_FRAME_TYPES:
        QUIC_BUG(quic_bug_10284_2) << "Unknown frame type encountered";
        break;
    }
  }

  // Output PCC DebugState on packet sent for analysis.
  if (connection_->sent_packet_manager()
          .GetSendAlgorithm()
          ->GetCongestionControlType() == kPCC) {
    PopulateTransportState(event->mutable_transport_state());
  }
}

void QuicTraceVisitor::PopulateFrameInfo(const QuicFrame& frame,
                                         quic_trace::Frame* frame_record) {
  switch (frame.type) {
    case STREAM_FRAME: {
      frame_record->set_frame_type(quic_trace::STREAM);

      quic_trace::StreamFrameInfo* info =
          frame_record->mutable_stream_frame_info();
      info->set_stream_id(frame.stream_frame.stream_id);
      info->set_fin(frame.stream_frame.fin);
      info->set_offset(frame.stream_frame.offset);
      info->set_length(frame.stream_frame.data_length);
      break;
    }

    case ACK_FRAME: {
      frame_record->set_frame_type(quic_trace::ACK);

      quic_trace::AckInfo* info = frame_record->mutable_ack_info();
      info->set_ack_delay_us(frame.ack_frame->ack_delay_time.ToMicroseconds());
      for (const auto& interval : frame.ack_frame->packets) {
        quic_trace::AckBlock* block = info->add_acked_packets();
        // We record intervals as [a, b], whereas the in-memory representation
        // we currently use is [a, b).
        block->set_first_packet(interval.min().ToUint64());
        block->set_last_packet(interval.max().ToUint64() - 1);
      }
      break;
    }

    case RST_STREAM_FRAME: {
      frame_record->set_frame_type(quic_trace::RESET_STREAM);

      quic_trace::ResetStreamInfo* info =
          frame_record->mutable_reset_stream_info();
      info->set_stream_id(frame.rst_stream_frame->stream_id);
      info->set_final_offset(frame.rst_stream_frame->byte_offset);
      info->set_application_error_code(frame.rst_stream_frame->error_code);
      break;
    }

    case CONNECTION_CLOSE_FRAME: {
      frame_record->set_frame_type(quic_trace::CONNECTION_CLOSE);

      quic_trace::CloseInfo* info = frame_record->mutable_close_info();
      info->set_error_code(frame.connection_close_frame->quic_error_code);
      info->set_reason_phrase(frame.connection_close_frame->error_details);
      info->set_close_type(static_cast<quic_trace::CloseType>(
          frame.connection_close_frame->close_type));
      info->set_transport_close_frame_type(
          frame.connection_close_frame->transport_close_frame_type);
      break;
    }

    case GOAWAY_FRAME:
      // Do not bother logging this since the frame in question is
      // gQUIC-specific.
      break;

    case WINDOW_UPDATE_FRAME: {
      bool is_connection =
          frame.window_update_frame.stream_id ==
          QuicUtils::GetInvalidStreamId(connection_->transport_version());
      frame_record->set_frame_type(is_connection ? quic_trace::MAX_DATA
                                                 : quic_trace::MAX_STREAM_DATA);

      quic_trace::FlowControlInfo* info =
          frame_record->mutable_flow_control_info();
      info->set_max_data(frame.window_update_frame.max_data);
      if (!is_connection) {
        info->set_stream_id(frame.window_update_frame.stream_id);
      }
      break;
    }

    case BLOCKED_FRAME: {
      bool is_connection =
          frame.blocked_frame.stream_id ==
          QuicUtils::GetInvalidStreamId(connection_->transport_version());
      frame_record->set_frame_type(is_connection ? quic_trace::BLOCKED
                                                 : quic_trace::STREAM_BLOCKED);

      quic_trace::FlowControlInfo* info =
          frame_record->mutable_flow_control_info();
      if (!is_connection) {
        info->set_stream_id(frame.window_update_frame.stream_id);
      }
      break;
    }

    case PING_FRAME:
    case MTU_DISCOVERY_FRAME:
    case HANDSHAKE_DONE_FRAME:
      frame_record->set_frame_type(quic_trace::PING);
      break;

    case PADDING_FRAME:
      frame_record->set_frame_type(quic_trace::PADDING);
      break;

    case STOP_WAITING_FRAME:
      // We're going to pretend those do not exist.
      break;

    // New IETF frames, not used in current gQUIC version.
    case NEW_CONNECTION_ID_FRAME:
    case RETIRE_CONNECTION_ID_FRAME:
    case MAX_STREAMS_FRAME:
    case STREAMS_BLOCKED_FRAME:
    case PATH_RESPONSE_FRAME:
    case PATH_CHALLENGE_FRAME:
    case STOP_SENDING_FRAME:
    case DATAGRAM_FRAME:
    case CRYPTO_FRAME:
    case NEW_TOKEN_FRAME:
    case ACK_FREQUENCY_FRAME:
    case IMMEDIATE_ACK_FRAME:
    case RESET_STREAM_AT_FRAME:
      break;

    case NUM_FRAME_TYPES:
      QUIC_BUG(quic_bug_10284_3) << "Unknown frame type encountered";
      break;
  }
}

void QuicTraceVisitor::OnIncomingAck(
    QuicPacketNumber ack_packet_number, EncryptionLevel ack_decrypted_level,
    const QuicAckFrame& ack_frame, QuicTime ack_receive_time,
    QuicPacketNumber /*largest_observed*/, bool /*rtt_updated*/,
    QuicPacketNumber /*least_unacked_sent_packet*/) {
  quic_trace::Event* event = pending_ack_event_;
  pending_ack_event_ = nullptr;
  if (event == nullptr) {
    event = trace_.add_events();
    event->set_time_us(ConvertTimestampToRecordedFormat(ack_receive_time));
    event->set_packet_number(ack_packet_number.ToUint64());
    event->set_event_type(quic_trace::PACKET_RECEIVED);
    PopulateTransportState(event->mutable_transport_state());
  }
  event->set_encryption_level(EncryptionLevelToProto(ack_decrypted_level));

  // TODO(vasilvv): consider removing this copy.
  QuicAckFrame copy_of_ack = ack_frame;
  PopulateFrameInfo(QuicFrame(&copy_of_ack), event->add_frames());
}

void QuicTraceVisitor::OnSendAlgorithmChanged(CongestionControlType type) {
  quic_trace::Event* event = trace_.add_events();
  event->set_event_type(quic_trace::UNKNOWN_EVENT);
  event->set_time_us(NowInRecordedFormat());
  JsonObject json(
      event->mutable_transport_state()->mutable_congestion_control_state());
  json.Field("schema_version", 1);
  json.Field("kind", "congestion_controller");
  json.Field("cc", ControllerName(type));
}

BbrSamplerDiagnostics* QuicTraceVisitor::GetBbrSamplerDiagnostics() {
  return level_ == QuicTraceLevel::kBasic ? nullptr : &sampler_diagnostics_;
}

void QuicTraceVisitor::OnBbrCongestionEvent(
    const CongestionEvent& event, const AckedPacketVector& acked,
    const LostPacketVector& lost,
    const BbrCongestionEventDiagnostics& diagnostics) {
  quic_trace::Event* record = trace_.add_events();
  record->set_time_us(ConvertTimestampToRecordedFormat(event.time));
  const bool from_ack = event.ack_packet_number.IsInitialized();
  if (from_ack) {
    record->set_event_type(quic_trace::PACKET_RECEIVED);
    record->set_packet_number(event.ack_packet_number.ToUint64());
    QUICHE_DCHECK(pending_ack_event_ == nullptr);
    pending_ack_event_ = record;
  } else {
    record->set_event_type(quic_trace::UNKNOWN_EVENT);
  }
  auto* state = record->mutable_transport_state();
  PopulateTransportState(state);

  QuicByteCount acked_bytes = 0;
  for (const auto& packet : acked) {
    acked_bytes += packet.bytes_acked;
  }
  QuicByteCount lost_bytes = 0;
  for (const auto& packet : lost) {
    lost_bytes += packet.bytes_lost;
  }
  const auto* sender = connection_->sent_packet_manager().GetSendAlgorithm();
  const CongestionControlType type = sender->GetCongestionControlType();
  JsonObject json(state->mutable_congestion_control_state());
  json.Field("schema_version", 1);
  json.Field("kind", "congestion_event");
  json.Field("event_id", ++event_id_);
  json.Field("cc", ControllerName(type));
  json.Field("trigger", from_ack ? "ack" : "loss_timer");
  json.Field("acked_packets", acked.size());
  json.Field("acked_bytes", acked_bytes);
  json.Field("lost_packets", lost.size());
  json.Field("lost_bytes", lost_bytes);
  json.Field("prior_inflight_bytes", event.prior_in_flight);
  json.Field("prior_cwnd_bytes", event.prior_cwnd);
  json.Field("rtt_updated", event.rtt_updated);
  if (event.has_ecn_counts) {
    json.Field("newly_acked_ect", event.newly_acked_ect);
    json.Field("newly_acked_ce", event.newly_acked_ce);
  }
  json.Field("sample_max_bandwidth_bps", diagnostics.sample_max_bandwidth);
  json.Field("max_sample_app_limited", diagnostics.max_sample_is_app_limited);
  json.Field("last_packet_app_limited", diagnostics.last_packet_is_app_limited);
  json.Field("bandwidth_filter_admitted",
             diagnostics.bandwidth_filter_admitted);
  json.Field("target_cwnd_bytes", diagnostics.target_cwnd);
  json.Field("cwnd_ack_aggregation_bytes", diagnostics.cwnd_ack_aggregation);

  QuicByteCount max_ack_height = 0;
  switch (type) {
    case kBBR:
      max_ack_height = WriteBbrState(
          json, static_cast<const BbrSender*>(sender)->ExportDebugState());
      break;
    case kBBRv2:
      max_ack_height = WriteBbrState(
          json, static_cast<const Bbr2Sender*>(sender)->ExportDebugState());
      break;
    case kBBRv3:
      max_ack_height = WriteBbrState(
          json, static_cast<const Bbr3Sender*>(sender)->ExportDebugState());
      break;
    default:
      QUICHE_DCHECK(false);
  }
  WriteAckAggregation(json, diagnostics, max_ack_height);
  if (diagnostics.sampler->collect_sample_details) {
    auto* out = json.Key("samples");
    out->push_back('[');
    bool first = true;
    for (const auto& sample : diagnostics.sampler->samples) {
      if (!first) {
        out->push_back(',');
      }
      first = false;
      WriteSample(out, sample);
    }
    out->push_back(']');
  }
}

void QuicTraceVisitor::OnPacketLoss(QuicPacketNumber lost_packet_number,
                                    EncryptionLevel encryption_level,
                                    TransmissionType /*transmission_type*/,
                                    QuicTime detection_time) {
  quic_trace::Event* event = trace_.add_events();
  event->set_time_us(ConvertTimestampToRecordedFormat(detection_time));
  event->set_event_type(quic_trace::PACKET_LOST);
  event->set_packet_number(lost_packet_number.ToUint64());
  PopulateTransportState(event->mutable_transport_state());
  event->set_encryption_level(EncryptionLevelToProto(encryption_level));
}

void QuicTraceVisitor::OnWindowUpdateFrame(const QuicWindowUpdateFrame& frame,
                                           const QuicTime& receive_time) {
  quic_trace::Event* event = trace_.add_events();
  event->set_time_us(ConvertTimestampToRecordedFormat(receive_time));
  event->set_event_type(quic_trace::PACKET_RECEIVED);
  event->set_packet_number(connection_->GetLargestReceivedPacket().ToUint64());

  PopulateFrameInfo(QuicFrame(frame), event->add_frames());
}

void QuicTraceVisitor::OnSuccessfulVersionNegotiation(
    const ParsedQuicVersion& version) {
  uint32_t tag =
      quiche::QuicheEndian::HostToNet32(CreateQuicVersionLabel(version));
  std::string binary_tag(reinterpret_cast<const char*>(&tag), sizeof(tag));
  trace_.set_protocol_version(binary_tag);
}

void QuicTraceVisitor::OnApplicationLimited() {
  quic_trace::Event* event = trace_.add_events();
  event->set_time_us(NowInRecordedFormat());
  event->set_event_type(quic_trace::APPLICATION_LIMITED);
}

void QuicTraceVisitor::OnAdjustNetworkParameters(QuicBandwidth bandwidth,
                                                 QuicTime::Delta rtt,
                                                 QuicByteCount /*old_cwnd*/,
                                                 QuicByteCount /*new_cwnd*/) {
  quic_trace::Event* event = trace_.add_events();
  event->set_time_us(NowInRecordedFormat());
  event->set_event_type(quic_trace::EXTERNAL_PARAMETERS);

  quic_trace::ExternalNetworkParameters* parameters =
      event->mutable_external_network_parameters();
  if (!bandwidth.IsZero()) {
    parameters->set_bandwidth_bps(bandwidth.ToBitsPerSecond());
  }
  if (!rtt.IsZero()) {
    parameters->set_rtt_us(rtt.ToMicroseconds());
  }
}

uint64_t QuicTraceVisitor::ConvertTimestampToRecordedFormat(
    QuicTime timestamp) {
  if (timestamp < start_time_) {
    QUIC_BUG(quic_bug_10284_4)
        << "Timestamp went back in time while recording a trace";
    return 0;
  }

  return (timestamp - start_time_).ToMicroseconds();
}

void QuicTraceVisitor::PopulateTransportState(
    quic_trace::TransportState* state) {
  const RttStats* rtt_stats = connection_->sent_packet_manager().GetRttStats();
  state->set_min_rtt_us(rtt_stats->min_rtt().ToMicroseconds());
  state->set_smoothed_rtt_us(rtt_stats->smoothed_rtt().ToMicroseconds());
  state->set_last_rtt_us(rtt_stats->latest_rtt().ToMicroseconds());

  const SendAlgorithmInterface* send_algorithm =
      connection_->sent_packet_manager().GetSendAlgorithm();
  state->set_cwnd_bytes(
      connection_->sent_packet_manager().GetCongestionWindowInBytes());
  QuicByteCount in_flight =
      connection_->sent_packet_manager().GetBytesInFlight();
  state->set_in_flight_bytes(in_flight);
  state->set_pacing_rate_bps(
      send_algorithm->PacingRate(in_flight).ToBitsPerSecond());
  state->set_bandwidth_estimate_bps(
      send_algorithm->BandwidthEstimate().ToBitsPerSecond());

  if (send_algorithm->GetCongestionControlType() == kPCC) {
    state->set_congestion_control_state(send_algorithm->GetDebugState());
  }
}

uint64_t QuicTraceVisitor::NowInRecordedFormat() {
  return ConvertTimestampToRecordedFormat(
      connection_->clock()->ApproximateNow());
}

}  // namespace quic
