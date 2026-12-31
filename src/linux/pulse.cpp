// ViceEditor on Linux - see pulse.h.
#include "pulse.h"
#include "pengvin.h"

#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace lnx {
namespace {
constexpr char kOurs[] = "viceeditor.stream"; // marks our own streams
struct Lock {
  pa_threaded_mainloop *l;
  explicit Lock(pa_threaded_mainloop *x) : l(x) { pa_threaded_mainloop_lock(l); }
  ~Lock() { pa_threaded_mainloop_unlock(l); }
};
void wake(void *l) { pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop *>(l), 0); }
struct Listing {
  pa_threaded_mainloop *loop;
  std::vector<Pulse::Input> found;
};
} // namespace

Pulse::Pulse() {
  loop_ = pa_threaded_mainloop_new();
  if (!loop_) return;
  ctx_ = pa_context_new(pa_threaded_mainloop_get_api(loop_), "Vice Editor");
  if (!ctx_) return;
  pa_context_set_state_callback(ctx_, [](pa_context *, void *l) { wake(l); }, loop_);
  if (pa_context_connect(ctx_, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0 || pa_threaded_mainloop_start(loop_) < 0) return;
  Lock l(loop_);
  for (;;) {
    const pa_context_state_t s = pa_context_get_state(ctx_);
    if (s == PA_CONTEXT_READY) ok_ = true;
    if (ok_ || !PA_CONTEXT_IS_GOOD(s)) break;
    pa_threaded_mainloop_wait(loop_);
  }
}
Pulse::~Pulse() {
  if (!loop_) return;
  pa_threaded_mainloop_stop(loop_);
  if (stream_) {
    pa_stream_disconnect(stream_);
    pa_stream_unref(stream_);
  }
  if (ctx_) {
    pa_context_disconnect(ctx_);
    pa_context_unref(ctx_);
  }
  pa_threaded_mainloop_free(loop_);
}
std::string Pulse::error() const { return ctx_ ? pa_strerror(pa_context_errno(ctx_)) : "no connection"; }

void Pulse::wait(pa_operation *op) {
  if (!op) return;
  while (pa_operation_get_state(op) == PA_OPERATION_RUNNING && PA_CONTEXT_IS_GOOD(pa_context_get_state(ctx_))) pa_threaded_mainloop_wait(loop_);
  pa_operation_unref(op);
}

std::vector<Pulse::Input> Pulse::gameInputs() {
  if (!ok_) return {};
  Lock l(loop_);
  Listing out{loop_, {}};
  wait(pa_context_get_sink_input_info_list(
      ctx_,
      [](pa_context *, const pa_sink_input_info *i, int end, void *u) {
        auto *o = static_cast<Listing *>(u);
        if (end) return wake(o->loop);
        const char *pid = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_PROCESS_ID);
        const char *node = pv::loaded() ? pa_proplist_gets(i->proplist, "node.name") : nullptr; // its stream may carry no pid
        if (((pid && atol(pid) == long(getpid())) || (node && !strcmp(node, "pengvin-audio"))) && !pa_proplist_contains(i->proplist, kOurs))
          o->found.push_back({i->index, i->sink, i->mute != 0, i->corked != 0});
      },
      &out));
  return out.found;
}
void Pulse::mute(uint32_t input, bool on) {
  if (!ok_) return;
  Lock l(loop_);
  wait(pa_context_set_sink_input_mute(ctx_, input, on, [](pa_context *, int, void *u) { wake(u); }, loop_));
}

bool Pulse::begin(int rate) {
  const pa_sample_spec spec{PA_SAMPLE_S16LE, uint32_t(rate), 2};
  pa_proplist *p = pa_proplist_new();
  pa_proplist_sets(p, kOurs, "1");
  pa_proplist_sets(p, PA_PROP_MEDIA_NAME, "Vice Editor");
  stream_ = pa_stream_new_with_proplist(ctx_, "Vice Editor", &spec, nullptr, p);
  pa_proplist_free(p);
  if (stream_) pa_stream_set_state_callback(stream_, [](pa_stream *, void *l) { wake(l); }, loop_);
  return stream_ != nullptr;
}
bool Pulse::started() {
  for (;;) {
    const pa_stream_state_t s = pa_stream_get_state(stream_);
    if (s == PA_STREAM_READY) return true;
    if (!PA_STREAM_IS_GOOD(s)) return false;
    pa_threaded_mainloop_wait(loop_);
  }
}
bool Pulse::play(int rate, uint32_t ms) {
  if (!ok_) return false;
  Lock l(loop_);
  if (!begin(rate)) return false;
  buffer_ = size_t(rate) * ms / 1000;
  const pa_buffer_attr a{uint32_t(-1), uint32_t(buffer_ * 4), 0, uint32_t(-1), uint32_t(-1)};
  return pa_stream_connect_playback(stream_, nullptr, &a, PA_STREAM_ADJUST_LATENCY, nullptr, nullptr) >= 0 && started();
}
bool Pulse::record(const Input &from, int rate) {
  if (!ok_) return false;
  Lock l(loop_);
  if (!begin(rate) || pa_stream_set_monitor_stream(stream_, from.index) < 0) return false;
  // The sink's monitor, narrowed to that one input by the line above.
  std::string monitor;
  struct Ask { pa_threaded_mainloop *loop; std::string *to; } ask{loop_, &monitor};
  wait(pa_context_get_sink_info_by_index(
      ctx_, from.sink,
      [](pa_context *, const pa_sink_info *i, int end, void *u) {
        auto *a = static_cast<Ask *>(u);
        if (end) return wake(a->loop);
        if (i->monitor_source_name) *a->to = i->monitor_source_name;
      },
      &ask));
  if (monitor.empty()) return false;
  const pa_buffer_attr a{uint32_t(-1), uint32_t(-1), uint32_t(-1), uint32_t(-1), uint32_t(rate / 100 * 4)};
  return pa_stream_connect_record(stream_, monitor.c_str(), &a,
                                  pa_stream_flags_t(PA_STREAM_ADJUST_LATENCY | PA_STREAM_DONT_MOVE | PA_STREAM_AUTO_TIMING_UPDATE | PA_STREAM_INTERPOLATE_TIMING)) >= 0 &&
         started();
}

size_t Pulse::writable() {
  Lock l(loop_);
  if (!stream_ || !PA_STREAM_IS_GOOD(pa_stream_get_state(stream_))) return size_t(-1);
  const size_t n = pa_stream_writable_size(stream_);
  if (n == size_t(-1)) return n;
  queued_ = buffer_ > n / 4 ? buffer_ - n / 4 : 0;
  return n / 4;
}
void Pulse::write(const int16_t *pcm, size_t frames) {
  Lock l(loop_);
  pa_stream_write(stream_, pcm, frames * 4, nullptr, 0, PA_SEEK_RELATIVE);
}
bool Pulse::read(std::vector<int16_t> &out, double &late) {
  Lock l(loop_);
  if (!stream_ || !PA_STREAM_IS_GOOD(pa_stream_get_state(stream_))) return false;
  while (pa_stream_readable_size(stream_) > 0) {
    const void *data = nullptr;
    size_t n = 0;
    if (pa_stream_peek(stream_, &data, &n) < 0) return false;
    if (!n) break;
    const size_t was = out.size();
    out.resize(was + n / 2); // zeros: a hole in the stream is silence
    if (data) memcpy(out.data() + was, data, n / 2 * 2);
    pa_stream_drop(stream_);
  }
  pa_usec_t us = 0;
  int negative = 0;
  late = pa_stream_get_latency(stream_, &us, &negative) == 0 && !negative && us < 1000000 ? double(us) * 1e-6 : 0.0;
  return true;
}
} // namespace lnx
