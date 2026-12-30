#include "RecordFile.h"

#include <cstdio>
#include <random>

// Without arguments: checks what decides about files and the times in them.
// record_test <video.h265|.h264> <sound.aac as ADTS> <out.mp4>: packs them, for other tools.

namespace {
bool Expect(bool good, const char *what) {
  printf("%s %s\n", what, good ? "ok" : "WRONG");
  return good;
}

bool CheckGate() {
  const double film = 1001.0 / 24000, game = 1001.0 / 60000;
  RecordGate gate;
  bool ok = Expect(gate.Open({0, 1920, 1080, game}, true, 1.0) && gate.Run() == 1,
                   "Recording starts at once:");
  // 2D, then a console that switches to 3D with some confusion on the way.
  int opened = 0;
  double openedAt = 0.0;
  for (double t = 1.1; t < 20.0; t += 0.02) {
    const bool lost = (t > 3.0 && t < 4.0) || (t > 5.0 && t < 5.5);
    const int before = gate.Run();
    gate.Open(t < 5.0   ? RecordGate::Signal{0, 1920, 1080, game}
              : t < 7.0 ? RecordGate::Signal{0, 1920, 2206, film}
                        : RecordGate::Signal{1, 1920, 2206, t < 12.0 ? film : 1.0 / 24},
              !lost, t);
    if (gate.Run() != before) {
      ++opened;
      openedAt = t;
    }
  }
  return Expect(opened == 1 && openedAt > 8.9 && openedAt < 9.1,
                "One new part after a switch, 2 seconds after the last change:") && ok;
}

// An hour of a console whose clock is a little off, with late frames, lost ones and a pause.
bool CheckTimes(double fps, double clockOff) {
  std::mt19937 random(1);
  std::uniform_real_distribution<double> jitter(0.0, 0.006);
  RecordTimes times;
  std::vector<double> truth; // where the sound puts each frame
  const double interval = 1.0 / fps, real = interval * (1.0 + clockOff);
  double at = 0.0, fileAt = 0.0;
  int64_t number = 0;
  for (int run = 0; run < 2; ++run) {
    const double start = at;
    times.StartRun(fileAt, interval * 1.01); // only roughly known
    double late = jitter(random);
    const double first = at + late;
    for (int i = 0; i < int(1800 * fps); ++i, at += real, ++number) {
      if (i % 5000 == 2500)
        continue; // lost, and counted
      if (i % 9000 == 4500)
        --number; // lost, and not counted
      if (i % 9000 == 4500)
        continue;
      late = i % 7000 < 8 && i > 7000 ? 0.12 - i % 7000 * 0.014 : jitter(random); // the PC was busy
      times.Add(at + (i == 0 ? first - start : late), number);
      truth.push_back(fileAt + at - start);
    }
    fileAt += at - start;
    at += 7.0;
  }
  uint32_t timescale = 0;
  const std::vector<int64_t> ticks = times.Compute(timescale);
  double worst = 0.0;
  bool rising = ticks.size() == truth.size() + 1;
  int odd = 0;
  for (size_t i = 0; i + 1 < ticks.size(); ++i) {
    worst = std::max(worst, std::abs(double(ticks[i]) / timescale - truth[i]));
    rising = rising && ticks[i + 1] > ticks[i];
    odd += std::abs(double(ticks[i + 1] - ticks[i]) / RecordTimes::kTicks - interval) > 1e-5;
  }
  const int lost = int(2 * (1800 * fps / 5000 + 1800 * fps / 9000)) + 3;
  printf("%.3f fps, clock off by %.0f ppm: at most %.1f ms from the sound, %d of up to %d "
         "frames longer, ", fps, clockOff * 1e6, worst * 1000.0, odd, lost);
  return Expect(rising && worst < 0.012 && odd <= lost, "times");
}

std::vector<uint8_t> Read(const char *name) {
  std::ifstream file(name, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}

int Pack(const char *video, const char *sound, const char *out) {
  const bool hevc = std::string(video).find("265") != std::string::npos;
  const std::vector<uint8_t> v = Read(video), s = Read(sound);
  Mp4File file;
  RecordTimes times;
  file.Open(out, hevc);
  times.StartRun(0.0, 1001.0 / 24000);
  // Frames start at an access unit delimiter.
  size_t begin = 0, frame = 0, soundAt = 0;
  const auto delimiter = [&](size_t i) {
    return i + 4 < v.size() && !v[i] && !v[i + 1] && v[i + 2] == 1 &&
           (hevc ? (v[i + 3] >> 1 & 63) == 35 : (v[i + 3] & 31) == 9);
  };
  for (size_t i = 1; i <= v.size(); ++i) {
    if (i < v.size() && !delimiter(i))
      continue;
    if (i > begin + 8) {
      file.AddVideo(v.data() + begin, i - begin, frame);
      times.Add(frame * 1001.0 / 24000, frame);
      ++frame;
      while (soundAt + 7 < s.size() && soundAt * 1.0 / s.size() < i * 1.0 / v.size()) {
        const size_t size = (s[soundAt + 3] & 3) << 11 | s[soundAt + 4] << 3 | s[soundAt + 5] >> 5;
        file.AddSound(s.data() + soundAt + 7, size - 7);
        soundAt += size;
      }
    }
    begin = i;
  }
  uint32_t timescale = 0;
  const auto ticks = times.Compute(timescale);
  return file.Finish(1920, 1080, ticks, timescale, 48000, 1024) ? 0 : 1;
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 4)
    return Pack(argv[1], argv[2], argv[3]);
  bool ok = CheckGate();
  for (double fps : {24000.0 / 1001, 25.0, 50.0, 60000.0 / 1001})
    for (double off : {0.0, 80e-6, -80e-6})
      ok = CheckTimes(fps, off) && ok;
  printf(ok ? "record_test passed\n" : "record_test FAILED\n");
  return ok ? 0 : 1;
}
