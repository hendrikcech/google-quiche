# Recording QUIC and BBR traces

Build the standalone client and server from the repository root. Use
`-c opt` for throughput measurements; Bazel's default `fastbuild` leaves
the C++ code unoptimized.

```sh
nix develop path:.
bazel build --lockfile_mode=off -c opt //quiche:quic_client //quiche:quic_server
```

For a local experiment, create a short-lived certificate for `localhost`:

```sh
openssl req -x509 -newkey rsa:2048 -nodes -days 1 \
  -subj /CN=localhost -addext subjectAltName=DNS:localhost \
  -keyout server.key -out server.crt
mkdir -p server-traces client-traces
```

Start the server:

```sh
bazel-bin/quiche/quic_server --port=6121 --certificate_file=server.crt \
  --key_file=server.key --generate_dynamic_responses=true \
  --cc=bbr3 --trace_dir=server-traces --trace_level=samples
```

In another `nix develop path:.` shell, request a 32 MiB response:

```sh
bazel-bin/quiche/quic_client --quiet=true --drop_response_body=true \
  --disable_certificate_verification=true \
  --trace_dir=client-traces --trace_level=basic \
  https://localhost:6121/33554432
```

The standalone platform in this checkout does not implement a default
certificate verifier. Use `--disable_certificate_verification=true` on a
controlled measurement path. A platform build that provides a verifier can
omit the flag and use a certificate trusted by the client. The numeric path
is the response body size in bytes.
Use one request on one connection. The server generates chunks on demand and
refills the same stream when it becomes writable. The client consumes the
body without retaining it. Its default receive windows are 6 MiB per stream
and 15 MiB per connection and are replenished as data is consumed.
To check a run, inspect native `BLOCKED` and `STREAM_BLOCKED` frames and
the sample `app_limited` flags during the middle of the response. BBRv1 also
marks samples during its ProbeRTT procedure as application-limited.

Both binaries accept `--cc=bbr1|bbr2|bbr3|cubic`. Omit it to use the normal
controller selection. The server is the bulk-data sender: collect its trace
to analyze downlink BBR. Tracing is disabled unless `--trace_dir` is set.
`--trace_level=basic` (the default) records native transport events.
`bbr` adds BBR event and ACK aggregation fields; `samples` also adds one
entry for each ACKed packet considered by the sampler. `--trace_dir` must
already exist. Each closed connection is written as a binary
`quic_trace.Trace` protobuf named `client-<connection-id-hex>-<random>.pb` or
`server-<connection-id-hex>-<random>.pb`. The random suffix is created
exclusively to prevent collisions and overwriting traces, including across
processes. A traced client sends a connection close when it exits, so the
server writes its trace while it is still running. A peer that disappears
without a close is detected by QUIC's normal idle timeout. Check stderr for
file creation or serialization errors.

## Reading the trace

Use the unmodified `quic_trace.proto` pinned in `MODULE.bazel`. With `protoc`
and the Python `protobuf` package available, generate the Python binding
from the Bazel dependency that was fetched for the build:

```sh
external="$(bazel info --lockfile_mode=off output_base)/external"
trace_repo="$(find "$external" -maxdepth 1 -name '*com_google_quic_trace' -print -quit)"
mkdir -p trace-bindings
protoc -I "$trace_repo" --python_out=trace-bindings \
  "$trace_repo/quic_trace/quic_trace.proto"
```

For example, `PYTHONPATH=trace-bindings python3 read_trace.py PATH_TO_TRACE`
with this `read_trace.py`:

```python
import json
import sys
from pathlib import Path

from quic_trace import quic_trace_pb2

trace = quic_trace_pb2.Trace.FromString(Path(sys.argv[1]).read_bytes())
for event in trace.events:
    state = event.transport_state
    if not state.HasField("congestion_control_state"):
        continue
    try:
        telemetry = json.loads(state.congestion_control_state)
    except json.JSONDecodeError:
        continue  # Older/native text diagnostics, e.g. PCC.
    if telemetry.get("kind") == "congestion_event":
        aggregation = telemetry["ack_aggregation"]
        print(event.time_us, telemetry["cc"], state.cwnd_bytes,
              aggregation["extra_acked_bytes"],
              aggregation["max_ack_height_bytes"],
              len(telemetry.get("samples", [])))
```

## Telemetry fields

Native `Event.time_us` is relative to trace start. Native `TransportState`
provides transport RTT, current in-flight bytes, cwnd, pacing rate and the
controller's public bandwidth estimate. JSON fields ending `_bps`, `_us`,
`_bytes` and `_pn` use bits per second, microseconds, bytes and packet
numbers. Sender timestamps in JSON use the sender's monotonic clock;
receiver timestamps use the separate peer clock. Compare timestamps only
within their own clock. `null` denotes an unavailable or unbounded operand;
a numeric zero is a value. Controller-specific fields may be absent.

Every JSON record has `schema_version` (currently `1`), `kind` and `cc`
(the instantiated algorithm). A `congestion_controller` record identifies
the initial controller and subsequent changes. A `congestion_event` record
has the following fields:

| Field | Meaning |
|---|---|
| `event_id`, `trigger` | Per-connection sequence starting at 1; `ack` or `loss_timer`. An ACK uses its real native packet number and frame. A timer uses `UNKNOWN_EVENT` with no packet number; individual native loss records are still present. |
| `acked_packets`, `acked_bytes`, `lost_packets`, `lost_bytes` | Newly ACKed/lost packets and bytes passed by the packet manager to congestion control. A spurious-loss ACK can contribute a packet but zero bytes. |
| `prior_inflight_bytes`, `prior_cwnd_bytes`, `rtt_updated` | Inflight and window before processing the event, and whether the transport updated RTT. Current values are in native `TransportState`. |
| `newly_acked_ect`, `newly_acked_ce` | Newly reported ECT and CE packet counts when ECN feedback is available. |
| `sample_max_bandwidth_bps`, `max_sample_app_limited` | Maximum selected by the sampler in this event, before the bandwidth filter. A zero maximum has no winning sample. |
| `last_packet_app_limited` | Application-limited flag in the sampler's selected last packet send state, which may come from a lost packet. Independent of the maximum sample's flag. |
| `bandwidth_filter_admitted` | The controller called its max-bandwidth filter with this event's sample. The filtered estimate need not change. |
| `target_cwnd_bytes`, `cwnd_ack_aggregation_bytes` | The actual target used before growth and mode/global limits, and the ACK aggregation term added to the target (before BBRv3 quantization). BBRv1 skips the target update in ProbeRTT. |
| `bbr` | Post-event controller model (below). |
| `ack_aggregation`, `samples` | Sampler and aggregation diagnostics (below). The `samples` array is present only at `samples` level. |

`bbr` includes `mode`, `round` (round-trip count), `min_rtt_us` and
`min_rtt_timestamp_us` (BBR's model), `pacing_gain`, `cwnd_gain`,
`bdp_bytes` (the model's bandwidth-delay product), `full_bandwidth_reached`,
`startup_bandwidth_baseline_bps`, `startup_rounds_without_growth` and
`end_of_app_limited_phase_pn`. BBRv1 adds `max_bandwidth_bps`, its
`gain_cycle_index` during ProbeBW, `recovery_state`, `recovery_window_bytes`,
`ack_aggregation_during_startup` and `expire_ack_aggregation_in_startup`.
BBRv2 and BBRv3 add `bandwidth_hi_bps` (filtered maximum), `bandwidth_lo_bps`,
`inflight_hi_bytes`, `inflight_lo_bytes` (bounds), and the ProbeBW `phase`.

### `samples`

| Field | Meaning |
|---|---|
| `pn`, `valid`, `invalid_reason` | ACKed packet number and sample status. Reasons are `spurious_loss` (ACK for a packet already declared lost), `untracked_packet`, `no_previous_ack`, `ack_time_not_increasing`, or `ack_before_sent_time`. |
| `send_rate_bps`, `ack_rate_bps`, `recv_rate_bps`, `sample_bps` | Send, ACK arrival and receiver rate components, and the final valid sample. The sampler uses an infinite send rate when the send interval is unusable, so that component does not constrain the sample. |
| `send_interval_us`, `ack_interval_us`, `recv_interval_us` | Intervals used to compute each rate, in the same order. |
| `sent_bytes_delta`, `acked_bytes_delta`, `recv_bytes_delta` | The byte numerators of the respective rate calculations. ACK and receiver rates share the same byte numerator. |
| `rtt_us`, `app_limited` | Raw sample RTT without subtracting delayed ACK time, and whether the sampler considered the sender application-limited when this packet was sent. |
| `a0_selection` | `send_state` if the reference was saved at packet send time, or `epoch_candidate` if the overestimate-avoidance heuristic selected a saved ACK point. |
| `receiver_clamp_available`, `receiver_clamp_applied` | Whether the sampler had an increasing pair of receiver timestamps for its rate calculation, and whether the receiver rate lowered the candidate. Receiver timestamp negotiation is independent of tracing. |
| `sent_time_us`, `previous_acked_sent_time_us` | Sender-clock timestamps at either end of the send-rate calculation. |
| `ack_time_us`, `previous_acked_time_us`, `a0_ack_time_us` | ACK arrival time, reference ACK time stored when the packet was sent, and the ACK time actually used as the rate reference. The latter two can differ. |
| `recv_time_us`, `previous_acked_recv_time_us`, `a0_recv_time_us` | Peer receive timestamps for this ACKed packet, the packet in the saved send state, and the reference point used by the sampler. |
| `total_sent_at_send_bytes`, `total_sent_at_previous_ack_bytes` | Cumulative sent bytes at the two send-rate endpoints. |
| `total_acked_at_send_bytes`, `total_acked_at_a0_bytes`, `total_acked_at_ack_bytes` | Cumulative ACKed bytes in the captured send state, at the selected reference, and as the sampler processes this packet. The rate numerator uses the latter two; the cumulative total can advance several times within a single ACK. |

### `ack_aggregation`

| Field | Meaning |
|---|---|
| `updated`, `loss_only`, `zero_newly_acked_bytes` | Whether the tracker actually processed newly delivered bytes, whether the event only declared loss, and whether the ACK vector was nonempty but did not deliver any sampler bytes. |
| `extra_acked_bytes`, `max_ack_height_bytes` | Instantaneous excess returned by the sampler and the controller's filtered maximum after processing the event. |
| `max_ack_height_before_update_bytes`, `max_ack_height_after_update_bytes` | The filtered maximum immediately before and after the sampler, before any subsequent controller reset. |
| `epoch_id`, `epoch_start_time_us`, `epoch_duration_us`, `epoch_bytes` | Number, start, elapsed time and total bytes of the current epoch. On reset these describe the new epoch; the duration is zero. Epoch IDs start at 1 once initialized. |
| `newly_acked_bytes`, `expected_bytes` | Bytes newly accounted for by the sampler and expected bytes for the current epoch when calculated. `expected_bytes` is null if the tracker did not calculate them for this epoch. |
| `bandwidth_bps`, `aggregation_threshold` | Actual bandwidth passed to the tracker, which can differ from the public bandwidth estimate, and the multiplier applied to expected bytes for the rate reset comparison. |
| `new_epoch`, `epoch_reset_reason`, `is_new_max_bandwidth` | Whether the epoch started on this event, one of `initialization`, `rate_threshold`, `forced_round`, or `none`, and whether the sample exceeded the sampler's prior maximum input. |
| `prior_epoch_bytes` | Accumulated bytes before adding this ACK's bytes or resetting. The rate reset compares this value against `aggregation_threshold * pre_reset_expected_bytes`. |
| `last_sent_before_epoch_pn`, `last_acked_pn` | Packet numbers used by the forced-round check. When enabled, this check restarts the epoch when an ACK covers a packet sent after the epoch began. |
| `pre_reset_epoch_id`, `pre_reset_epoch_start_us`, `pre_reset_epoch_duration_us`, `pre_reset_expected_bytes` | Measurement of the previous epoch on a reset. Initialization and forced-round resets do not compute expected bytes for the discarded epoch. |
| `filter_recalculation_enabled`, `filter_recalculated`, `filter_reset`, `filter_reset_after_update` | Whether a higher bandwidth can cause the sampler to recalculate stored heights, whether it did so, whether the tracker reset the windowed filter's estimates, and whether BBRv1 explicitly reset the filter afterward during Startup. |
| `filter_window_rounds`, `start_new_epoch_after_full_round`, `limit_by_send_rate`, `overestimate_avoidance_enabled` | Filter window length used for this event, the optional forced-round reset, whether the maximum send rate participates in selecting tracker bandwidth, and whether the sampler uses the A0 overestimate-avoidance heuristic. |

## Interpreting BBR measurements

An individual bandwidth sample is the lesser of the send and ACK arrival
rates, further limited by the receiver rate if suitable receive timestamps
are available. Each computed rate divides `bytes * 8_000_000` by the
interval in microseconds, rounding down to an integer and keeping at least
1 bit/s for a nonzero byte count. An ACK can produce several samples. The
event maximum is a candidate for a windowed bandwidth filter; an
application-limited candidate below the current maximum is typically
excluded. ACK aggregation is a
separate calculation: `extra_acked_bytes` measures instantaneous excess over
expected delivery, while `max_ack_height_bytes` is its windowed maximum.
Expected delivery is `bandwidth_bps * elapsed_us / 8_000_000`, rounded down.
BBR can raise its window through this compensation even if its filtered
bandwidth does not increase. A new aggregation epoch returns zero excess,
and does not prove that the preceding ACKs were unaggregated.

## Run length and interpretation

The trace stays in memory until the connection closes. Native packet
records grow with the number of packets, and `samples` adds a JSON record
for every packet considered by the BBR sampler. Budget process memory as
well as disk space. Protobuf serialization has an approximately 2 GiB
per-message limit. Use a smaller transfer or a lower trace level if needed.

For scale, three repeats of a 32 MiB BBRv3 loopback transfer in a Bazel
fastbuild produced these medians. Only the server trace level changed;
the client used `basic` for every run. CPU includes trace serialization on
server close. Goodput is the response size divided by the client's elapsed
wall time, including connection setup.

| Server trace level | Goodput (Mbit/s) | Server CPU (s) | Peak server RSS (MiB) | Trace (MiB) |
|---|---:|---:|---:|---:|
| Off | 51.4 | 5.14 | 18.5 | — |
| `basic` | 48.1 | 5.54 | 28.4 | 1.15 |
| `bbr` | 47.3 | 5.63 | 36.8 | 8.07 |
| `samples` | 43.8 | 6.09 | 67.5 | 29.43 |

These are local measurements; host load, packet rate and ACK frequency
affect the costs. The 32 MiB loopback runs using BBRv1, BBRv2 and BBRv3
showed no flow-control-blocked frames. In the middle 90% of the response,
BBRv2 and BBRv3 logged no application-limited samples; BBRv1 logged
198 of 24,801 (184 sent in ProbeRTT). Recheck these conditions on the
measurement path.

The telemetry describes BBR's internal observations. Without independent
per-packet network timestamps it does not establish one-way delay or
where in the network packets were compressed.
