// ViceEditor on Linux - sound through PulseAudio, or PipeWire's stand-in for it.
#pragma once
#include <pulse/pulseaudio.h>

#include <cstdint>
#include <string>
#include <vector>

namespace lnx {

class Pulse { // one connection, with a thread of its own
public:
  Pulse();
  ~Pulse();
  bool ok() const { return ok_; }
  std::string error() const;

  struct Input { uint32_t index, sink; bool muted, corked; };
  std::vector<Input> gameInputs(); // what this process plays, but for our own streams
  void mute(uint32_t input, bool on);

  // 16-bit stereo. record: what one of the inputs plays.
  bool play(int rate, uint32_t bufferMs);
  bool record(const Input &from, int rate);

  size_t writable();            // frames there is room for; size_t(-1): the stream is gone
  void write(const int16_t *pcm, size_t frames);
  size_t queued() const { return queued_; } // frames not heard yet, as of writable()
  // Appends what has come in; false: the stream is gone. late: seconds since its last sample was heard.
  bool read(std::vector<int16_t> &out, double &late);

private:
  pa_threaded_mainloop *loop_ = nullptr;
  pa_context *ctx_ = nullptr;
  pa_stream *stream_ = nullptr;
  size_t queued_ = 0, buffer_ = 0;
  bool ok_ = false;
  void wait(pa_operation *op); // locked
  bool begin(int rate);        // locked: makes the stream
  bool started();              // locked
};

} // namespace lnx
