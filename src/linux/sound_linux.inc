// ViceEditor on Linux - recording, playing and muting (included by ve/sound.cpp,
// in its unnamed namespace; the Windows versions are beside the include).
void fill(int16_t *out, UINT32 frames, double lead, double &pos, std::shared_ptr<const Pcm> &cur, std::shared_ptr<const Pcm> &curRadio,
          float &gain, float &radioGain);

const GUID kSession = {}; // our streams carry a mark of their own (pulse.cpp)

void record(Take &t) {
  bool told = false;
  while (t.state == 0 && !g_quit) { // again when the game opens another stream
    lnx::Pulse p;
    const std::vector<lnx::Pulse::Input> in = p.gameInputs();
    auto from = std::find_if(in.begin(), in.end(), [](const lnx::Pulse::Input &i) { return !i.corked; });
    if (from == in.end() || !p.record(*from, kRate)) {
      if (!told)
        game::log("sound: %s", !p.ok() ? ("no sound server (" + p.error() + ")").c_str()
                               : from == in.end() ? "the game plays nothing yet"
                                                  : ("the game's sound can't be recorded (" + p.error() + ")").c_str());
      told = true;
      for (int i = 0; i < 25 && t.state == 0 && !g_quit; ++i) Sleep(20);
      continue;
    }
    if (in.size() > 1) game::log("sound: the game plays %d streams; the first is recorded", int(in.size()));
    Pcm part;
    double late = 0;
    while (t.state == 0 && !g_quit && p.read(part, late)) {
      if (!part.empty()) {
        const size_t frames = part.size() / 2;
        const double when = clockNow() - late - double(frames) / kRate;
        if (t.pcm.empty()) t.start = when;
        t.heard = true;
        // A gap (another stream, nothing playing): silence up to where this belongs.
        const double behind = (when - t.start) * kRate - double(t.pcm.size() / 2);
        if (behind > kRate * 0.1 && behind < kRate * 3600.0) t.pcm.resize(t.pcm.size() + size_t(behind) * 2, 0);
        t.pcm.insert(t.pcm.end(), part.begin(), part.end());
        part.clear();
      }
      Sleep(10);
    }
  }
}

void playLoop() {
  lnx::Pulse p;
  bool there = p.play(kRate, 50);
  if (!there) game::log("sound: can't play in the editor (%s)", p.error().c_str());
  double pos = 0, idleSince = clockNow();
  std::shared_ptr<const Pcm> cur, curRadio;
  float gain = 0, radioGain = 0;
  Pcm out;
  while (there && !g_quit) {
    const size_t n = p.writable();
    if (n == size_t(-1)) there = false;
    else if (n) {
      out.resize(n * 2);
      fill(out.data(), UINT32(n), double(p.queued()) / kRate, pos, cur, curRadio, gain, radioGain);
      p.write(out.data(), n);
    }
    if (gain > 0.f || radioGain > 0.f) idleSince = clockNow();
    else if (clockNow() - idleSince > 10.0) break; // play() starts it again
    Sleep(8);
  }
  if (!there)
    for (int i = 0; i < 40 && !g_quit; ++i) Sleep(50); // don't hammer a missing server
}

int setMuted(bool mute, bool all, std::vector<std::wstring> &ours) {
  static std::unique_ptr<lnx::Pulse> s_pulse; // the mute thread's, one at a time
  if (!s_pulse || !s_pulse->ok()) s_pulse = std::make_unique<lnx::Pulse>();
  int changed = 0;
  for (const lnx::Pulse::Input &i : s_pulse->gameInputs()) {
    const std::wstring name = std::to_wstring(i.index);
    const bool known = std::find(ours.begin(), ours.end(), name) != ours.end();
    if (mute == i.muted || (!mute && !all && !known)) continue;
    s_pulse->mute(i.index, mute);
    ++changed;
    if (mute && !known) ours.push_back(name);
  }
  if (!mute) s_pulse.reset();
  return changed;
}
