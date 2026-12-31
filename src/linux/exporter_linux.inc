// ViceEditor on Linux - ffmpeg, PNGs and where exports go (included by
// ve/exporter.cpp, in its unnamed namespace).
std::string ffmpegPath() {
  std::string p = paths::iniString("FfmpegPath", "");
  if (!p.empty() && paths::exists(p)) return p;
  p = paths::root() + "\\ffmpeg";
  if (access(lnx::posix(p.c_str()).c_str(), X_OK) == 0) return p;
  const char *path = getenv("PATH");
  std::string dirs = path ? path : "/usr/local/bin:/usr/bin";
  for (size_t i = 0; i <= dirs.size();) {
    const size_t e = std::min(dirs.find(':', i), dirs.size());
    p = dirs.substr(i, e - i) + "/ffmpeg";
    if (e > i && access(p.c_str(), X_OK) == 0) return p;
    i = e + 1;
  }
  return "";
}

struct Encoder {
  int pid = -1, in = -1;
  // args as the Windows build puts them together: parts in "..." belong in one piece.
  bool open(const std::string &exe, const std::string &args) {
    std::vector<std::string> list{lnx::posix(exe.c_str())};
    std::string part;
    bool quoted = false, any = false;
    for (char c : args) {
      if (c == '"') quoted = !quoted, any = true;
      else if (c == ' ' && !quoted) {
        if (any) list.push_back(part);
        part.clear();
        any = false;
      } else part += c, any = true;
    }
    if (any) list.push_back(part);
    // A socket, not a pipe: writing to an ffmpeg that is gone would end the game with SIGPIPE.
    int s[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s) != 0) return false;
    const int log = ::open(lnx::posix((paths::sub("Temp") + "\\ffmpeg.log").c_str()).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    pid = lnx::spawn(list, s[1], log, log);
    close(s[1]);
    if (log >= 0) close(log);
    if (pid <= 0) {
      close(s[0]);
      return false;
    }
    if (!lnx::onPengvin()) setpriority(PRIO_PROCESS, id_t(pid), 5);
    in = s[0];
    return true;
  }
  bool write(const uint8_t *p, size_t n) {
    while (n) {
      const ssize_t put = send(in, p, std::min<size_t>(n, 1u << 24), MSG_NOSIGNAL);
      if (put < 0 && errno == EINTR) continue;
      if (put <= 0) return false;
      p += put;
      n -= size_t(put);
    }
    return true;
  }
  bool finish(bool wait) {
    if (in >= 0) close(in);
    in = -1;
    if (pid <= 0) return false;
    if (!wait) lnx::stop(pid);
    int how = 0;
    for (const ULONGLONG until = GetTickCount64() + 10 * 60 * 1000; !(how = lnx::ended(pid, false)) && GetTickCount64() < until;) Sleep(10);
    if (!how) lnx::stop(pid);
    pid = -1;
    if (how == 3) game::log("export: how ffmpeg ended isn't known; see Temp/ffmpeg.log");
    return how == 1;
  }
};

bool writePng(const std::string &path, const uint8_t *rgba, uint32_t w, uint32_t h) {
  std::vector<uint8_t> rgb(size_t(w) * h * 3);
  for (size_t i = 0, n = size_t(w) * h; i < n; ++i) memcpy(&rgb[i * 3], rgba + i * 4, 3);
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) return false;
  const int made = stbi_write_png_to_func([](void *to, void *p, int n) { fwrite(p, 1, size_t(n), static_cast<FILE *>(to)); }, f, int(w), int(h), 3,
                                          rgb.data(), int(w * 3));
  const bool ok = made && !ferror(f);
  return fclose(f) == 0 && ok;
}

// No save dialog: it would open behind a full-screen game. A new name each time,
// in ExportFolder, or ViceEditor/Exports.
std::string freeName(const std::string &name, bool pictures, const std::string &ext) {
  std::string dir = paths::iniString("ExportFolder", "");
  if (dir.empty()) dir = paths::sub("Exports");
  if (!paths::exists(dir) && !CreateDirectoryA(dir.c_str(), nullptr)) {
    game::log("export: the folder %s isn't there", dir.c_str());
    return "";
  }
  for (int i = 1; i < 10000; ++i) {
    const std::string base = dir + "\\" + name + (i > 1 ? " (" + std::to_string(i) + ")" : "");
    const std::string first = base + (pictures ? "_000000." : ".") + ext;
    if (paths::exists(first)) continue;
    const std::string out = lnx::posix((base + (pictures ? "_0000." : ".") + ext).c_str());
    game::log("export: to %s", out.c_str());
    return out;
  }
  return "";
}
