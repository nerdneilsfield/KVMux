#include "network/relay_server.hpp"

#include "input/us_ascii_text.hpp"
#include "network/kcp_channel.hpp"
#include "network/media_codec_wire.hpp"
#include "network/relay_selection.hpp"
#include "network/relay_session.hpp"
#include "network/source_admission.hpp"
#include "video/video_processor.hpp"
extern "C" {
#include <libswscale/swscale.h>
}
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <random>
#include <stdexcept>
#include <thread>
#include <utility>

namespace kvmux::relay {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
std::uint64_t random_id() {
  std::random_device random;
  std::uint64_t value{};
  while (!value) value = (std::uint64_t(random()) << 32U) ^ random();
  return value;
}
std::uint32_t milliseconds(Clock::time_point now) {
  return static_cast<std::uint32_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          now.time_since_epoch())
          .count());
}
}  // namespace
struct RelayServer::Impl {
  CaptureSource* capture;
  Ch9329ControlSink* sink;
  wire::RelayRole role;
  EncoderFactory encoder_factory;
  ServerOptions options;
  std::uint64_t next_paste_job_id{1};
  std::uint16_t bound_control{}, bound_video{};
  std::optional<udp::Socket> control_socket, video_socket;
  std::atomic<bool> stopping{false};
  std::thread network_worker, media_worker;
  std::mutex media_mutex;
  std::condition_variable media_wake;
  // One ordered output slot. Credit is granted only when the pacer is empty.
  std::optional<MediaFrame> offer;
  std::uint64_t media_generation{};
  bool credit{}, keyframe{};
  std::string media_error;
  bool failed{};
  std::string failure;
  ServerSnapshot snapshot;

  Impl(CaptureSource* c, Ch9329ControlSink* s, EncoderFactory f)
      : capture(c),
        sink(s),
        role(!c && s   ? wire::RelayRole::control
             : c && !s ? wire::RelayRole::video
                       : wire::RelayRole::both),
        encoder_factory(std::move(f)) {}

  void media_loop() {
    if (!capture) return;
    std::unique_ptr<VideoEncoder> codec;
    VideoProcessor processor;
    std::unique_ptr<SwsContext, decltype(&sws_freeContext)> scaler(
        nullptr, sws_freeContext);
    // Reused while the encoder holds no reference to its buffers.
    AvFramePtr converted;
    std::uint64_t generation{};
    bool waiting_idr = true;
    bool poll_now{};
    bool reported_output{};
    auto report_encoder = [&] {
      auto detail = codec->diagnostic().detail;
      std::lock_guard lock(media_mutex);
      if (generation == media_generation)
        snapshot.encoder_diagnostic = std::move(detail);
    };
    Clock::time_point next_source{};
    auto reset_codec = [&] {
      if (codec) {
        codec->shutdown();
        codec.reset();
      }
    };
    try {
      while (!stopping) {
        std::uint64_t wanted{};
        bool work{}, refresh{};
        std::chrono::microseconds interval;
        {
          std::unique_lock lock(media_mutex);
          // A just-submitted frame is polled at once instead of after 2 ms.
          if (!std::exchange(poll_now, false))
            media_wake.wait_for(lock, 2ms, [&] {
              return stopping || generation != media_generation || keyframe;
            });
          if (stopping) break;
          wanted = media_generation;
          refresh = std::exchange(keyframe, false);
          work = credit && !offer;
          interval = snapshot.admission_interval;
        }
        if (generation != wanted) {
          reset_codec();
          generation = wanted;
          waiting_idr = true;
          next_source = {};
          if (generation && options.codec != VideoCodec::mjpeg) {
            std::string error;
            codec = encoder_factory(options.encoder_backend, error);
            if (!codec) throw std::runtime_error("H.26x encoder: " + error);
            const auto mode = capture->snapshot().actual_mode;
            CodecConfig settings;
            settings.width = mode.width;
            settings.height = mode.height;
            settings.fps_numerator =
                static_cast<std::uint32_t>(mode.frame_rate.numerator);
            settings.fps_denominator =
                static_cast<std::uint32_t>(mode.frame_rate.denominator);
            settings.codec = options.codec;
            settings.priority = options.priority;
            settings.bitrate = options.bitrate;
            settings.generation = generation;
            // Some UVC modes advertise 240 Hz as 750012/3125. Keep the
            // capture clock untouched and bound only the encoder time base.
            if (settings.fps_numerator > 240ULL * settings.fps_denominator &&
                settings.fps_numerator * 100ULL <=
                    24001ULL * settings.fps_denominator) {
              settings.fps_numerator = 240;
              settings.fps_denominator = 1;
            }
            auto result = codec->configure(settings);
            if (!result.ok()) throw std::runtime_error(result.message);
            reported_output = false;
            report_encoder();
          }
        }
        if (!generation) continue;
        if (refresh && codec) {
          waiting_idr = true;
          const auto result = codec->request_keyframe();
          if (!result.ok()) throw std::runtime_error(result.message);
        }
        if (!work) continue;
        auto publish = [&](MediaFrame frame) {
          std::lock_guard lock(media_mutex);
          if (media_generation == generation && !offer && credit) {
            offer = std::move(frame);
            credit = false;
          }
        };
        if (codec) {
          EncodedAccessUnit unit;
          const auto result = codec->poll(unit);
          if (result.ok()) {
            if (!unit.encoded_sequence || unit.generation != generation)
              throw std::runtime_error("Invalid encoder sequence/generation");
            if (waiting_idr && !unit.idr) continue;
            auto bytes = encode_annex_b(unit);
            if (bytes.empty())
              throw std::runtime_error("Invalid H.26x access unit");
            if (!reported_output) {
              report_encoder();
              reported_output = true;
            }
            waiting_idr = false;
            publish({options.codec, generation, unit.encoded_sequence, unit.idr,
                     std::move(bytes), unit.arrival});
            continue;  // Never overwrite an ordered output slot.
          }
          if (result.status != CodecStatus::again)
            throw std::runtime_error(result.message);
        }
        // Drain delayed codec output above even when source admission is slow.
        if (Clock::now() < next_source) continue;
        auto sample = capture->take_latest_sample();
        if (!sample || Clock::now() - sample->arrival >= 250ms) {
          std::this_thread::sleep_for(2ms);
          continue;
        }
        next_source = Clock::now() + interval;
        {
          std::lock_guard lock(media_mutex);
          ++snapshot.source_admissions;
        }
        if (!codec) {
          auto bytes = encode_mjpeg(*sample);
          if (bytes.empty()) throw std::runtime_error("Invalid MJPEG capture");
          publish({VideoCodec::mjpeg, generation, sample->sequence, false,
                   std::move(bytes), sample->arrival});
          continue;
        }
        if (!sample->raw || sample->mjpeg)
          throw std::runtime_error("H.26x capture is not raw");
        auto frame = processor.process(std::move(*sample));
        if (!frame) throw std::runtime_error(processor.last_error());
        auto input = frame->frame;
        if (input->format != AV_PIX_FMT_NV12 &&
            input->format != AV_PIX_FMT_YUV420P) {
          // Convert straight to the format the encoder consumes without a
          // second copy: NV12 for hardware, YUV420P for libx264/libx265.
          const auto target = codec->backend() != CodecBackend::ffmpeg_software
                                  ? AV_PIX_FMT_NV12
                                  : AV_PIX_FMT_YUV420P;
          if (!converted || converted->format != target ||
              converted->width != input->width ||
              converted->height != input->height ||
              !av_frame_is_writable(converted.get())) {
            converted = AvFramePtr(av_frame_alloc(),
                                   [](AVFrame* f) { av_frame_free(&f); });
            if (!converted)
              throw std::runtime_error("H.26x frame allocation failed");
            converted->format = target;
            converted->width = input->width;
            converted->height = input->height;
            if (av_frame_get_buffer(converted.get(), 32) < 0)
              throw std::runtime_error("H.26x frame storage allocation failed");
          }
          // Assign only what the encoder reads: copy_props would append side
          // data to the reused frame on every pass.
          converted->color_primaries = input->color_primaries;
          converted->color_trc = input->color_trc;
          converted->sample_aspect_ratio = input->sample_aspect_ratio;
          scaler.reset(sws_getCachedContext(
              scaler.release(), input->width, input->height,
              static_cast<AVPixelFormat>(input->format), input->width,
              input->height, target, SWS_FAST_BILINEAR, nullptr, nullptr,
              nullptr));
          const int matrix = input->colorspace == AVCOL_SPC_BT709
                                 ? SWS_CS_ITU709
                                 : SWS_CS_ITU601;
          const bool rgb = input->format == AV_PIX_FMT_BGRA ||
                           input->format == AV_PIX_FMT_RGBA;
          const int full =
              rgb || input->color_range == AVCOL_RANGE_JPEG ? 1 : 0;
          converted->color_range = full ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
          converted->colorspace =
              matrix == SWS_CS_ITU709 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
          if (!scaler ||
              sws_setColorspaceDetails(
                  scaler.get(), sws_getCoefficients(matrix), full,
                  sws_getCoefficients(matrix), full, 0, 1 << 16, 1 << 16) < 0 ||
              sws_scale(scaler.get(), input->data, input->linesize, 0,
                        input->height, converted->data,
                        converted->linesize) != input->height)
            throw std::runtime_error("H.26x conversion failed");
          input = converted;
        }
        EncoderInput value;
        value.frame = std::move(input);
        value.generation = generation;
        value.capture_sequence = sample->sequence;
        value.arrival = sample->arrival;
        value.pts_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                           sample->arrival.time_since_epoch())
                           .count();
        const auto result = codec->submit(value);
        if (!result.ok() && result.status != CodecStatus::again)
          throw std::runtime_error(result.message);
        poll_now = true;
      }
    } catch (const std::exception& error) {
      std::lock_guard lock(media_mutex);
      media_error = error.what();
    }
    reset_codec();
  }

  bool bind_sockets(std::string& error) {
    control_socket =
        udp::Socket::bind(options.bind_address, options.control_port, error);
    if (!control_socket) return false;
    if (role != wire::RelayRole::control) {
      video_socket =
          udp::Socket::bind(options.bind_address, options.video_port, error);
      if (!video_socket) {
        control_socket.reset();
        return false;
      }
    }
    return true;
  }

  enum class Recovery { none, session, sockets, media };
  void run() {
    while (!stopping) {
      const auto recovery = serve();
      if (stopping || recovery == Recovery::media) return;
      if (recovery == Recovery::session) {
        spdlog::warn("Relay: KCP session lost, waiting for a new client");
        continue;
      }
      control_socket.reset();
      video_socket.reset();
      std::string error;
      spdlog::warn("Relay: UDP socket error, rebinding {} on ports {}/{}",
                   options.bind_address, options.control_port,
                   options.video_port);
      {
        std::unique_lock lock(media_mutex);
        media_wake.wait_for(lock, 200ms, [&] { return stopping.load(); });
      }
      while (!stopping && !bind_sockets(error)) {
        std::unique_lock lock(media_mutex);
        if (!snapshot.rebinding)
          spdlog::warn("Relay: {}. Check the local address and ports.", error);
        snapshot.rebinding = true;
        media_wake.wait_for(lock, 1s, [&] { return stopping.load(); });
      }
      if (stopping) return;
      std::lock_guard lock(media_mutex);
      snapshot.rebinding = false;
      spdlog::info("Relay: UDP listener restored");
    }
  }

  Recovery serve() {
    ServerSession session(options.codec, role);
    std::unique_ptr<KcpChannel> kcp;
    std::unique_ptr<MediaPacer> pacer;
    std::optional<SourceAdmission> admission;
    udp::Endpoint peer;
    std::optional<wire::StateAck> ack;
    std::optional<wire::Status> status;
    std::optional<wire::PasteStatus> paste_status;
    std::vector<std::vector<std::uint8_t>> control_output;
    std::size_t control_index{};
    struct Pending {
      std::vector<std::uint8_t> body;
      Clock::time_point deadline;
    };
    std::optional<Pending> pending;
    struct Sent {
      std::uint64_t sequence{};
      Clock::time_point arrival{}, completed{};
    };
    std::deque<Sent> history;
    std::optional<Sent> sending;
    struct PendingProof {
      udp::Datagram packet;
      Clock::time_point received_at;
    };
    std::optional<PendingProof> pending_proof;
    auto status_at = Clock::time_point{};
    auto paste_status_at = Clock::time_point{};
    auto recovery = Recovery::none;
    auto request_refresh = [&] {
      std::lock_guard lock(media_mutex);
      keyframe = true;
      media_wake.notify_one();
    };
    bool has_control = false;
    auto revoke = [&] {
      if (!has_control) return;
      sink->cancel_ascii_paste();
      sink->set_control_active(false);
      sink->release_all();
      ack.reset();
    };
    auto actions = [&](const SessionActions& batch) {
      for (const auto& action : batch) {
        switch (action.kind) {
          case SessionAction::Kind::send_raw:
            if (control_socket->send_to(action.peer, action.datagram) ==
                udp::SendStatus::error)
              recovery = Recovery::sockets;
            break;
          case SessionAction::Kind::established:
            kcp = std::make_unique<KcpChannel>(session.tuple().conversation);
            history.clear();
            sending.reset();
            pending.reset();
            pending_proof.reset();
            ack.reset();
            status_at = {};
            paste_status_at = {};
            control_output.clear();
            control_index = 0;
            has_control = session.active_role() != wire::RelayRole::video;
            revoke();
            if (session.active_role() != wire::RelayRole::control) {
              pacer = std::make_unique<MediaPacer>(
                  options.codec, session.welcome().generation,
                  options.transport_bytes_per_second, Clock::now());
              {
                std::lock_guard lock(media_mutex);
                const auto nominal = snapshot.nominal_interval;
                snapshot = {};
                snapshot.nominal_interval = snapshot.admission_interval =
                    nominal;
                snapshot.generation = session.welcome().generation;
                snapshot.transport_bytes_per_second =
                    options.transport_bytes_per_second;
                admission.emplace(snapshot.generation, nominal);
                media_generation = session.welcome().generation;
                offer.reset();
                credit = true;
                keyframe = true;
              }
              media_wake.notify_one();
            }
            break;
          case SessionAction::Kind::revoke_input:
            revoke();
            break;
          case SessionAction::Kind::state_ack:
            ack = action.ack;
            break;
          case SessionAction::Kind::paste_ready:
            paste_status = action.paste_status;
            if (action.paste_status &&
                action.paste_status->state == wire::PasteState::finished) {
              const auto live = session.paste_status();
              const bool rejects_other =
                  live && live->state != wire::PasteState::finished &&
                  live->transaction_id != action.paste_status->transaction_id;
              if (!rejects_other && has_control) sink->cancel_ascii_paste();
            }
            break;
          case SessionAction::Kind::expired:
            admission.reset();
            revoke();
            has_control = false;
            kcp.reset();
            pacer.reset();
            pending.reset();
            pending_proof.reset();
            sending.reset();
            history.clear();
            ack.reset();
            status.reset();
            paste_status.reset();
            control_output.clear();
            control_index = 0;
            {
              std::lock_guard lock(media_mutex);
              media_generation = 0;
              offer.reset();
              credit = false;
              const auto nominal = snapshot.nominal_interval;
              snapshot = {};
              snapshot.nominal_interval = snapshot.admission_interval = nominal;
              snapshot.transport_bytes_per_second =
                  options.transport_bytes_per_second;
            }
            media_wake.notify_one();
            break;
          default:
            break;
        }
      }
    };
    while (!stopping && recovery == Recovery::none) {
      auto now = Clock::now();
      std::vector<udp::Datagram> received;
      received.reserve(32);
      // Wait for the next packet the pacer can send instead of a fixed 1 ms:
      // its bucket is only a few packets deep, so how often this loop wakes
      // sets the stream rate. A packet held back by a full socket buffer is
      // retried shortly.
      std::chrono::nanoseconds first_wait = 1ms;
      if (pending) {
        first_wait = 200us;
      } else if (pacer) {
        if (const auto due = pacer->next_deadline(now))
          first_wait =
              std::clamp<std::chrono::nanoseconds>(*due - now, 0ns, 1ms);
      }
      for (unsigned i = 0; i < 32; ++i) {
        auto input = control_socket->receive(i == 0 ? first_wait : 0ns);
        if (input.status == udp::ReceiveStatus::idle) break;
        if (input.status == udp::ReceiveStatus::error) {
          recovery = Recovery::sockets;
          break;
        }
        if (input.status == udp::ReceiveStatus::datagram)
          received.push_back(std::move(input.datagram));
      }
      if (recovery != Recovery::none) break;
      // Raw cancellation overtakes reliable edges already in this bounded
      // batch.
      std::stable_sort(received.begin(), received.end(),
                       [](const auto& a, const auto& b) {
                         auto ea = wire::decode_envelope(a.bytes),
                              eb = wire::decode_envelope(b.bytes);
                         return (ea && ea->kind == wire::EnvelopeKind::cancel) >
                                (eb && eb->kind == wire::EnvelopeKind::cancel);
                       });
      for (const auto& packet : received) {
        now = Clock::now();
        auto envelope = wire::decode_envelope(packet.bytes);
        if (!envelope) continue;
        if (envelope->kind == wire::EnvelopeKind::kcp) {
          if (kcp && session.matches(packet.source, envelope->tuple))
            (void)kcp->input(envelope->body);
          continue;
        }
        bool valid_video = false;
        if (envelope->kind == wire::EnvelopeKind::proof &&
            session.matches(packet.source, envelope->tuple)) {
          const auto proof = std::get<wire::Proof>(
              *wire::decode_raw(envelope->kind, envelope->body));
          if (session.active_role() == wire::RelayRole::control) {
            // No sent frames. Session still requires video_fresh.
            valid_video = true;
          } else if (proof.active && proof.video_fresh && sending &&
                     sending->sequence == proof.presented_sequence) {
            // Data can complete at the receiver before paced parity is
            // locally sent. Defer one proof, never authorize an unsent
            // frame; ServerSession still checks original issue time.
            bool newer = true;
            if (pending_proof) {
              const auto previous =
                  wire::decode_envelope(pending_proof->packet.bytes);
              const auto value = std::get<wire::Proof>(
                  *wire::decode_raw(previous->kind, previous->body));
              newer = proof.challenge > value.challenge;
            }
            if (newer) pending_proof = PendingProof{packet, now};
            continue;
          } else {
            valid_video = std::any_of(
                history.begin(), history.end(), [&](const Sent& frame) {
                  return frame.sequence == proof.presented_sequence &&
                         now - frame.arrival < 500ms;
                });
          }
        }
        SessionIds ids;
        if (envelope->kind == wire::EnvelopeKind::hello &&
            session.phase() == SessionPhase::idle) {
          ids = {random_id(), random_id(),
                 static_cast<std::uint32_t>(random_id())};
          if (!ids.conversation) ids.conversation = 1;
        }
        actions(session.on_datagram(packet.source, packet.bytes, now, ids,
                                    valid_video));
        if (session.matches(packet.source, envelope->tuple))
          peer = packet.source;
      }
      now = Clock::now();
      if (pending_proof) {
        const auto envelope =
            wire::decode_envelope(pending_proof->packet.bytes);
        const auto proof = std::get<wire::Proof>(
            *wire::decode_raw(envelope->kind, envelope->body));
        const bool complete =
            std::any_of(history.begin(), history.end(), [&](const Sent& frame) {
              return frame.sequence == proof.presented_sequence &&
                     now - frame.arrival < 500ms;
            });
        if (complete) {
          auto pending = std::move(*pending_proof);
          pending_proof.reset();
          // The proof was on time when received. Only a completed frame
          // may authorize it; session leases start at this real instant.
          actions(session.on_datagram(pending.packet.source,
                                      pending.packet.bytes, now, {}, true,
                                      pending.received_at));
        } else if (!sending || sending->sequence != proof.presented_sequence) {
          // Never turn an unsent frame into an invalid proof that can
          // affect the current control lease.
          pending_proof.reset();
        }
      }
      const auto lease = session.control_deadline();
      if (has_control) {
        if (lease && now < *lease) {
          sink->set_control_active(true);
          sink->update_ui_heartbeat();
        } else
          sink->set_control_active(false);
      }
      if (recovery != Recovery::none) break;
      if (!kcp) continue;
      for (unsigned i = 0; i < 32; ++i) {
        auto bytes = kcp->receive();
        if (!bytes) break;
        auto message =
            wire::decode_control(*bytes, wire::Direction::client_to_server);
        if (!message) continue;
        now = Clock::now();
        if (auto value = std::get_if<wire::Cancel>(&*message))
          actions(session.cancel(*value, now));
        else if (auto value = std::get_if<wire::Sync>(&*message)) {
          if (has_control &&
              session.check_sync(*value, now) == InputGate::allowed)
            actions(session.sync_submitted(
                *value,
                sink->synchronize({value->epoch, value->intent, value->revision,
                                   value->state}),
                now));
        } else if (auto value = std::get_if<wire::Edge>(&*message)) {
          if (has_control) {
            auto gate = session.check_edge(*value, now);
            if (gate == InputGate::allowed)
              actions(session.edge_submitted(
                  *value,
                  sink->submit({value->epoch, value->source_sequence, now,
                                value->payload}),
                  now));
            else if (gate == InputGate::recovery_required)
              actions(session.edge_submitted(
                  *value, kvmux::SubmitResult::not_ready, now));
          }
        } else if (auto value = std::get_if<wire::PasteBegin>(&*message)) {
          actions(session.paste_begin(*value, now));
        } else if (auto value = std::get_if<wire::PasteChunk>(&*message)) {
          actions(session.paste_chunk(*value, now));
        } else if (auto value = std::get_if<wire::PasteExecute>(&*message)) {
          actions(session.paste_execute(*value, now));
          if (has_control) {
            if (auto bytes = session.pending_paste_bytes()) {
              const auto mapped = map_us_ascii_text(std::string_view(
                  reinterpret_cast<const char*>(bytes->data()), bytes->size()));
              if (!mapped) {
                sink->cancel_ascii_paste();
                actions(session.paste_start_failed(now));
              } else {
                AsciiPasteJob job;
                job.gestures.reserve(mapped.gestures.size());
                for (auto& gesture : mapped.gestures)
                  job.gestures.push_back(std::move(gesture.edges));
                const auto owner = session.pending_paste_owner();
                const auto job_id = next_paste_job_id++;
                if (owner && sink->prepare_ascii_paste({job_id, owner->first,
                                                        owner->second,
                                                        std::move(job)}) ==
                                 kvmux::SubmitResult::accepted)
                  actions(session.paste_started(job_id, now));
                else {
                  sink->cancel_ascii_paste();
                  actions(session.paste_start_failed(now));
                }
              }
            }
          }
        } else if (auto value = std::get_if<wire::PasteCancel>(&*message)) {
          actions(session.paste_cancel(*value, now));
        } else if (auto value = std::get_if<wire::PasteKeepalive>(&*message)) {
          actions(session.paste_keepalive(*value, now));
        } else if (auto value = std::get_if<wire::MediaFeedback>(&*message)) {
          if (admission &&
              admission->feedback(value->generation, value->stats, now)) {
            std::lock_guard lock(media_mutex);
            ++snapshot.feedback_samples;
          }
        } else if (auto value = std::get_if<wire::RefreshRequest>(&*message)) {
          if (pacer && value->generation == session.welcome().generation)
            request_refresh();
        }
        if (!kcp) break;
      }
      if (!kcp) continue;
      now = Clock::now();
      // KCP controls and terminal serial state take precedence over expiry
      // at this instant. Status transmission may remain coalesced, but the
      // snapshot must be applied every loop before the deadline pass.
      // tick() can expire the session and destroy this channel.
      if (has_control)
        actions(session.update_ascii_paste(sink->ascii_paste_snapshot(), now));
      actions(session.tick(now));
      // Paste update and tick() both report expiry through actions(), which
      // resets this channel. The null test above does not cover that.
      if (kcp.get() == nullptr) continue;
      if (has_control)
        actions(session.update_control_snapshot(sink->snapshot(), now));
      // Serial progress status is coalesced after its state was sampled.
      if (has_control && now - status_at >= 50ms) {
        const auto value = sink->snapshot();
        status = wire::Status{value.epoch,
                              value.state,
                              value.target_usb_ready,
                              value.release_confirmed,
                              session.canceled_through(),
                              value.ordinary_input_pending,
                              value.completed_ordinary_sequence};
        status_at = now;
      }
      auto submit = [&](const wire::Control& value) {
        if (!kcp) return false;
        auto bytes =
            wire::encode_control(value, wire::Direction::server_to_client);
        return bytes && kcp->submit(*bytes) == SubmitResult::accepted;
      };
      if (ack && submit(*ack)) ack.reset();
      // Progress snapshots are lossy by design. Keep the latest one, but
      // publish at most once per 50 ms so they cannot starve keepalives.
      if (paste_status && now - paste_status_at >= 50ms &&
          submit(*paste_status)) {
        paste_status.reset();
        paste_status_at = now;
      }
      if (status && submit(*status)) status.reset();
      // Retain a bounded KCP batch across UDP would-block. Updating before
      // it drains makes KCP append to its bounded callback queue and fails
      // a healthy connection under temporary socket backpressure.
      auto drain_control = [&] {
        for (unsigned i = 0; i < 32 && control_index < control_output.size();
             ++i) {
          auto bytes =
              wire::encode_envelope({wire::EnvelopeKind::kcp, session.tuple(),
                                     control_output[control_index]});
          if (!bytes) {
            recovery = Recovery::session;
            return false;
          }
          auto result = control_socket->send_to(peer, *bytes);
          if (result == udp::SendStatus::would_block) return false;
          if (result != udp::SendStatus::sent) {
            recovery = Recovery::sockets;
            return false;
          }
          ++control_index;
        }
        return control_index == control_output.size();
      };
      if (!drain_control()) continue;
      if (!kcp) continue;
      kcp->update(milliseconds(now));
      if (kcp->failed()) {
        recovery = Recovery::session;
        continue;
      }
      control_output = kcp->take_datagrams();
      control_index = 0;
      (void)drain_control();
      if (recovery != Recovery::none) break;
      if (!pacer) continue;
      now = Clock::now();
      admission->poll(now);
      {
        std::lock_guard lock(media_mutex);
        snapshot.admission_interval = admission->interval();
        if (admission->latest()) snapshot.feedback = *admission->latest();
        snapshot.feedback_delta = admission->delta();
        snapshot.pacer = pacer->stats();
      }
      auto record_reason = [&](MediaReason reason) {
        std::lock_guard lock(media_mutex);
        if (snapshot.last_reason != reason)
          spdlog::debug("Relay media reason={}", media_reason_name(reason));
        snapshot.last_reason = reason;
      };
      while (!history.empty() &&
             (history.size() > 512 || now - history.front().arrival >= 500ms))
        history.pop_front();
      auto expired = pacer->poll(now);
      if (expired.reason != MediaReason::none) {
        record_reason(expired.reason);
        sending.reset();
        if (expired.needs_idr) request_refresh();
      }
      if (pending && now >= pending->deadline) {
        auto result = pacer->discard(MediaReason::sender_deadline);
        record_reason(result.reason);
        pending.reset();
        sending.reset();
        if (result.needs_idr) request_refresh();
      }
      if (!pending && pacer->can_start(now)) {
        std::optional<MediaFrame> frame;
        {
          std::lock_guard lock(media_mutex);
          frame = std::exchange(offer, std::nullopt);
        }
        if (frame) {
          Sent candidate{frame->sequence, frame->first_arrival, {}};
          auto result = pacer->submit(std::move(*frame), now);
          if (result.accepted) {
            sending = candidate;
            record_reason(MediaReason::none);
          } else {
            record_reason(result.reason);
            if (result.needs_idr) request_refresh();
          }
        }
      }
      // Send a bounded batch before returning to challenge/control service.
      // Two packets per loop cannot drain 4K/8K MJPEG, which may contain
      // thousands of fragments, before its source-age deadline.
      for (unsigned i = 0; i < 32; ++i) {
        now = Clock::now();
        if (!pending) {
          auto deadline = pacer->active_deadline();
          auto body = pacer->next_datagram(now);
          if (!body) break;
          pending = Pending{std::move(*body), *deadline};
        }
        auto bytes = wire::encode_envelope(
            {wire::EnvelopeKind::media, session.tuple(), pending->body});
        auto result = video_socket->send_to(peer, *bytes);
        if (result == udp::SendStatus::would_block) break;
        if (result != udp::SendStatus::sent) {
          recovery = Recovery::sockets;
          break;
        }
        pending.reset();
        if (!pacer->active_deadline() && sending) {
          sending->completed = Clock::now();
          history.push_back(*sending);
          sending.reset();
          if (history.size() > 512) history.pop_front();
        }
      }
      {
        std::lock_guard lock(media_mutex);
        if (!pending && pacer->can_start(Clock::now()) && !offer) {
          credit = true;
          media_wake.notify_one();
        }
        if (!media_error.empty()) {
          spdlog::error("Relay media: {}", media_error);
          recovery = Recovery::media;
        }
      }
    }
    revoke();
    {
      std::lock_guard lock(media_mutex);
      if (!media_error.empty()) {
        failed = true;
        failure = media_error;
        recovery = Recovery::media;
      }
      const auto nominal = snapshot.nominal_interval;
      snapshot = {};
      snapshot.nominal_interval = snapshot.admission_interval = nominal;
      snapshot.transport_bytes_per_second = options.transport_bytes_per_second;
      keyframe = false;
      media_generation = 0;
      credit = false;
      offer.reset();
    }
    media_wake.notify_one();
    return recovery;
  }
};
RelayServer::RelayServer(CaptureSource* c, Ch9329ControlSink* s,
                         EncoderFactory f)
    : impl_(std::make_unique<Impl>(c, s, std::move(f))) {}
RelayServer::~RelayServer() { stop(); }
bool RelayServer::start(const ServerOptions& options, std::string& error) {
  auto& p = *impl_;
  if (p.network_worker.joinable()) {
    error = "Relay already running";
    return false;
  }
  error.clear();
  if (!p.capture && !p.sink) {
    error = "Relay requires capture, serial, or both";
    return false;
  }
  if (!options.transport_bytes_per_second ||
      options.transport_bytes_per_second > 1'000'000'000 ||
      (p.role != wire::RelayRole::control && options.control_port &&
       options.control_port == options.video_port)) {
    error =
        "UDP ports must differ and transport rate must be 1..1000000000 "
        "bytes/s";
    return false;
  }
  p.options = options;
  if (p.role != wire::RelayRole::control) {
    auto capture = p.capture->snapshot();
    if (capture.state == CaptureState::starting &&
        capture.actual_mode.delivered_format == PixelFormat::unknown) {
      const auto deadline = Clock::now() + 5s;
      do {
        std::this_thread::sleep_for(10ms);
        capture = p.capture->snapshot();
      } while (capture.state == CaptureState::starting &&
               Clock::now() < deadline);
      if (capture.state != CaptureState::streaming) {
        if (capture.state == CaptureState::starting)
          error = "Capture startup timed out";
        else
          error = capture.error.empty() ? "Capture is not streaming"
                                        : capture.error;
        return false;
      }
    }
    const auto& mode = capture.actual_mode;
    try {
      select_mode(std::span<const CaptureMode>(&mode, 1), 0, options.codec);
    } catch (const std::exception& e) {
      error = e.what();
      return false;
    }
    if (options.codec != VideoCodec::mjpeg &&
        (!options.bitrate || options.bitrate > 100'000'000)) {
      error = "H.26x bitrate must be 1..100000000 bits/s";
      return false;
    }
    std::lock_guard lock(p.media_mutex);
    p.snapshot = {};
    p.snapshot.transport_bytes_per_second = options.transport_bytes_per_second;
    p.snapshot.nominal_interval = p.snapshot.admission_interval =
        std::chrono::microseconds(std::max<std::int64_t>(
            1, 1'000'000LL * mode.frame_rate.denominator /
                   mode.frame_rate.numerator));
  }
  if (!p.bind_sockets(error)) return false;
  // Preserve OS-assigned ports across recovery. Readers never access sockets
  // while the network worker replaces them.
  p.bound_control = p.options.control_port =
      p.control_socket->local_port().value_or(0);
  p.bound_video = p.options.video_port =
      p.video_socket ? p.video_socket->local_port().value_or(0) : 0;
  p.stopping = false;
  p.media_error.clear();
  p.failed = false;
  p.failure.clear();
  if (p.role != wire::RelayRole::control)
    p.media_worker = std::thread([&p] { p.media_loop(); });
  p.network_worker = std::thread([&p] { p.run(); });
  return true;
}
void RelayServer::stop() noexcept {
  auto& p = *impl_;
  p.stopping = true;
  p.media_wake.notify_all();
  if (p.network_worker.joinable()) p.network_worker.join();
  if (p.media_worker.joinable()) p.media_worker.join();
  if (p.sink) {
    p.sink->set_control_active(false);
    p.sink->release_all();
  }
  p.control_socket.reset();
  p.video_socket.reset();
  p.bound_control = p.bound_video = 0;
  std::lock_guard lock(p.media_mutex);
  p.snapshot.rebinding = false;
}
ServerSnapshot RelayServer::snapshot() const {
  std::lock_guard lock(impl_->media_mutex);
  auto value = impl_->snapshot;
  value.failed = impl_->failed;
  value.failure = impl_->failure;
  return value;
}
std::uint16_t RelayServer::control_port() const { return impl_->bound_control; }
std::uint16_t RelayServer::video_port() const { return impl_->bound_video; }
}  // namespace kvmux::relay
