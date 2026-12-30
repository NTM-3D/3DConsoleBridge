#pragma once

#include "Pacing.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

// Decides which captured frames belong in a recording. While a console switches its mode, the
// signal comes and goes and can look like something else for a moment. Nothing is recorded until
// it has stayed the same for two seconds, so that never makes a file.
class RecordGate {
public:
  struct Signal {
    int layout = 0;
    unsigned width = 0, height = 0; // as captured
    double interval = 0.0;          // seconds per frame, roughly
  };
  static bool SameRate(double a, double b) { return std::abs(a / b - 1.0) < 0.02; }

  // Call for every frame. `present` is false while the console sends nothing.
  bool Open(const Signal &s, bool present, double now) {
    if (!present || m_since == 0.0 || s.layout != m_signal.layout || s.width != m_signal.width ||
        s.height != m_signal.height || !SameRate(s.interval, m_signal.interval)) {
      m_settle = m_begun ? 2.0 : 0.0; // what is there when the recording starts has settled
      m_begun = true;
      m_since = present ? now : 0.0;
      m_signal = s;
      m_open = false;
    }
    if (!m_open && present && now - m_since >= m_settle) {
      m_open = true;
      ++m_run;
    }
    return m_open;
  }

  bool IsOpen() const { return m_open; }
  int Run() const { return m_run; } // counts the stretches without an interruption

private:
  Signal m_signal;
  double m_since = 0.0; // 0 = no signal
  double m_settle = 0.0;
  bool m_begun = false;
  bool m_open = false;
  int m_run = 0;
};

// When every frame of a file is shown. The video keeps the exact rate of the console, such as
// 24000/1001. The clocks of console and PC differ a little, so that the sound, which is
// recorded by the PC's clock, would drift away over an hour. Therefore the length of a second
// of the video is adjusted to what the PC measured.
class RecordTimes {
public:
  static constexpr int64_t kTicks = 240000; // per second, whole numbers for all usual rates

  // `at` is where in the file it starts, in seconds. A rough `interval` is enough.
  void StartRun(double at, double interval) { m_runs.push_back({at, interval, m_frames.size()}); }
  // `arrival` is the PC's time in seconds, `number` counts the frames of the console.
  void Add(double arrival, int64_t number) { m_frames.push_back({arrival, number}); }
  size_t Count() const { return m_frames.size(); }

  // The time of every frame, in units of 1 / `timescale` seconds, with the end of the last one
  // behind them.
  std::vector<int64_t> Compute(uint32_t &timescale) const {
    double real = 0.0, nominal = 0.0;
    std::vector<int64_t> places;
    std::vector<Run> runs = m_runs;
    for (size_t r = 0; r < runs.size(); ++r) {
      Run &run = runs[r];
      const size_t end = r + 1 < runs.size() ? runs[r + 1].first : m_frames.size();
      run.interval = Interval(run, end);
      double base = 0.0;
      int64_t missed = 0;
      for (size_t i = run.first; i < end; ++i) {
        const auto late = [&](size_t j) {
          return m_frames[j].arrival - m_frames[run.first].arrival - base -
                 (m_frames[j].number - m_frames[run.first].number + missed) * run.interval;
        };
        // Frames that nobody counted: all that follow are too late, not just a few.
        double least = late(i);
        for (size_t j = i; j < end && j < i + 30; ++j)
          least = std::min(least, late(j));
        if (least > run.interval * 0.6)
          missed += std::lround(least / run.interval);
        base += late(i) * 0.01; // follows the difference between the clocks
        const int64_t place = m_frames[i].number - m_frames[run.first].number + missed;
        places.push_back(i == run.first ? 0 : std::max(place, places.back() + 1));
      }
      if (end > run.first) {
        real += m_frames[end - 1].arrival - m_frames[run.first].arrival;
        nominal += places.back() * run.interval;
      }
    }
    double ratio = 1.0;
    if (nominal > 30.0) // shorter ones can't drift
      ratio = std::clamp(real / nominal, 0.9995, 1.0005);
    timescale = static_cast<uint32_t>(std::lround(kTicks / ratio));

    std::vector<int64_t> ticks;
    int64_t next = 0;
    for (size_t r = 0; r < runs.size(); ++r) {
      const size_t end = r + 1 < runs.size() ? runs[r + 1].first : m_frames.size();
      const int64_t start =
          std::max(next, static_cast<int64_t>(std::llround(runs[r].at * timescale)));
      for (size_t i = runs[r].first; i < end; ++i) {
        ticks.push_back(start + std::llround(places[i] * runs[r].interval * kTicks));
        next = start + std::llround((places[i] + 1) * runs[r].interval * kTicks);
      }
    }
    ticks.push_back(next);
    return ticks;
  }

private:
  struct Run {
    double at, interval;
    size_t first;
  };
  struct Frame {
    double arrival;
    int64_t number;
  };

  // Measured over the whole run, because 23.976 and 24 can't be told apart at its start.
  double Interval(const Run &run, size_t end) const {
    constexpr size_t kMean = 24; // frames at either end, because each can come late
    if (end - run.first < 100)
      return VideoInterval(run.interval);
    double seconds = 0.0, frames = 0.0;
    for (size_t i = 0; i < kMean; ++i) {
      seconds += m_frames[end - 1 - i].arrival - m_frames[run.first + i].arrival;
      frames += double(m_frames[end - 1 - i].number - m_frames[run.first + i].number);
    }
    return VideoInterval(seconds / frames);
  }

  std::vector<Run> m_runs;
  std::vector<Frame> m_frames;
};

// Writes an MP4 file with one video and one sound track. The tables that players need come last,
// so a file is only complete after Finish().
class Mp4File {
public:
  // `path` is in whatever form std::ofstream takes here.
  template <typename Char> bool Open(const Char *path, bool hevc) {
    m_hevc = hevc;
    m_buffer.resize(1 << 20);
    m_file.rdbuf()->pubsetbuf(m_buffer.data(), static_cast<std::streamsize>(m_buffer.size()));
    m_file.open(path, std::ios::binary);
    Box head;
    head.Begin("ftyp").Text("isom").U32(512).Text("isom").Text("mp42").Text(hevc ? "hvc1" : "avc1").End();
    m_mdat = head.data.size();
    head.U32(1).Text("mdat").U64(0); // its size is filled in at the end
    Write(head.data.data(), head.data.size());
    return m_file.good();
  }

  // Parameter sets, if the encoder gives them apart from the frames.
  void AddHeader(const uint8_t *data, size_t size) { SplitVideo(data, size); }

  // One encoded frame, as Annex B. `frame` is its number in the order in which they are shown.
  void AddVideo(const uint8_t *data, size_t size, size_t frame) {
    const std::vector<uint8_t> sample = SplitVideo(data, size);
    if (sample.empty())
      return;
    m_order.push_back(frame);
    m_keys.push_back(m_isKey);
    Append(m_video, sample.data(), sample.size());
  }

  void AddSound(const uint8_t *data, size_t size) { Append(m_sound, data, size); }

  // `times` as from RecordTimes, `priming` = samples at the start that belong to no sound.
  bool Finish(unsigned width, unsigned height, const std::vector<int64_t> &times,
              uint32_t timescale, uint32_t soundRate, uint32_t priming) {
    const uint64_t size = m_written - m_mdat;
    const bool any = !m_order.empty() && !m_parameters[kSps].empty();
    if (any) {
      Box moov;
      WriteTables(moov, width, height, times, timescale, soundRate, priming);
      Write(moov.data.data(), moov.data.size());
      Box length;
      length.U64(size);
      m_file.seekp(static_cast<std::streamoff>(m_mdat + 8));
      m_file.write(reinterpret_cast<const char *>(length.data.data()), 8);
    }
    m_file.close();
    return any && !m_file.fail();
  }

  bool Good() const { return m_file.good(); }
  uint64_t Size() const { return m_written; }

private:
  enum { kVps, kSps, kPps };

  struct Box {
    std::vector<uint8_t> data;
    std::vector<size_t> open;

    Box &U8(uint32_t v) { data.push_back(static_cast<uint8_t>(v)); return *this; }
    Box &U16(uint32_t v) { return U8(v >> 8).U8(v); }
    Box &U32(uint32_t v) { return U16(v >> 16).U16(v); }
    Box &U64(uint64_t v) { return U32(static_cast<uint32_t>(v >> 32)).U32(static_cast<uint32_t>(v)); }
    Box &Text(const char *text) { return Bytes(reinterpret_cast<const uint8_t *>(text), strlen(text)); }
    Box &Bytes(const uint8_t *bytes, size_t size) {
      data.insert(data.end(), bytes, bytes + size);
      return *this;
    }
    Box &Zeros(size_t count) { data.insert(data.end(), count, 0); return *this; }
    Box &Begin(const char *type) {
      open.push_back(data.size());
      return U32(0).Text(type);
    }
    Box &End() {
      const size_t at = open.back(), size = data.size() - at;
      open.pop_back();
      for (int i = 0; i < 4; ++i)
        data[at + i] = static_cast<uint8_t>(size >> (24 - 8 * i));
      return *this;
    }
  };

  struct Track {
    struct Chunk { uint64_t offset; uint32_t samples; };
    std::vector<uint32_t> sizes;
    std::vector<Chunk> chunks;
  };

  void Write(const uint8_t *data, size_t size) {
    m_file.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
    m_written += size;
  }

  void Append(Track &track, const uint8_t *data, size_t size) {
    if (m_last != &track) // samples in a row form a chunk
      track.chunks.push_back({m_written, 0});
    m_last = &track;
    ++track.chunks.back().samples;
    track.sizes.push_back(static_cast<uint32_t>(size));
    Write(data, size);
  }

  // Replaces the start codes by lengths, and takes out what goes into the tables instead.
  std::vector<uint8_t> SplitVideo(const uint8_t *data, size_t size) {
    std::vector<uint8_t> sample;
    m_isKey = false;
    const auto start = [&](size_t from) { // of the next unit, behind its start code
      for (size_t i = from; i + 3 <= size; ++i)
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
          return i + 3;
      return size;
    };
    for (size_t at = start(0); at < size;) {
      const size_t next = start(at);
      size_t end = next == size ? size : next - 3;
      while (end > at && data[end - 1] == 0) // belongs to the next start code
        --end;
      if (end > at) {
        const int type = m_hevc ? data[at] >> 1 & 63 : data[at] & 31;
        const int set = m_hevc ? type - 32 : type == 7 ? kSps : type == 8 ? kPps : -1;
        const bool delimiter = type == (m_hevc ? 35 : 9);
        if (set >= kVps && set <= kPps) {
          if (m_parameters[set].empty())
            m_parameters[set].assign(data + at, data + end);
        } else if (!delimiter) {
          m_isKey = m_isKey || (m_hevc ? type >= 16 && type <= 21 : type == 5);
          const auto length = static_cast<uint32_t>(end - at);
          for (int shift = 24; shift >= 0; shift -= 8)
            sample.push_back(static_cast<uint8_t>(length >> shift));
          sample.insert(sample.end(), data + at, data + end);
        }
      }
      at = next;
    }
    return sample;
  }

  void WriteDecoderConfig(Box &b) const {
    if (!m_hevc) {
      const std::vector<uint8_t> &sps = m_parameters[kSps], &pps = m_parameters[kPps];
      b.Begin("avcC").U8(1).U8(sps[1]).U8(sps[2]).U8(sps[3]).U8(0xFF).U8(0xE1);
      b.U16(static_cast<uint32_t>(sps.size())).Bytes(sps.data(), sps.size());
      b.U8(1).U16(static_cast<uint32_t>(pps.size())).Bytes(pps.data(), pps.size());
      if (sps[1] >= 100) // High: 4:2:0 with 8 bits
        b.U8(0xFD).U8(0xF8).U8(0xF8).U8(0);
      b.End();
      return;
    }
    // Profile and level are the 12 bytes from the fourth on, without the escape bytes.
    std::vector<uint8_t> plain;
    int zeros = 0;
    for (uint8_t byte : m_parameters[kSps]) {
      if (zeros >= 2 && byte == 3) {
        zeros = 0;
        continue;
      }
      zeros = byte == 0 ? zeros + 1 : 0;
      plain.push_back(byte);
    }
    plain.resize(std::max<size_t>(plain.size(), 15));
    b.Begin("hvcC").U8(1).Bytes(plain.data() + 3, 12);
    b.U16(0xF000).U8(0xFC).U8(0xFD).U8(0xF8).U8(0xF8).U16(0); // 4:2:0 with 8 bits
    b.U8(((plain[2] >> 1 & 7) + 1) << 3 | (plain[2] & 1) << 2 | 3).U8(3);
    for (int i = kVps; i <= kPps; ++i) {
      const std::vector<uint8_t> &set = m_parameters[i];
      b.U8(0x80 | (32 + i)).U16(1).U16(static_cast<uint32_t>(set.size()));
      b.Bytes(set.data(), set.size());
    }
    b.End();
  }

  static void WriteSizes(Box &b, const Track &track) {
    b.Begin("stsc").U32(0);
    const size_t countAt = b.data.size();
    uint32_t entries = 0, last = 0;
    b.U32(0);
    for (size_t i = 0; i < track.chunks.size(); ++i)
      if (track.chunks[i].samples != last) {
        last = track.chunks[i].samples;
        ++entries;
        b.U32(static_cast<uint32_t>(i + 1)).U32(last).U32(1);
      }
    for (int i = 0; i < 4; ++i)
      b.data[countAt + i] = static_cast<uint8_t>(entries >> (24 - 8 * i));
    b.End();
    b.Begin("stsz").U32(0).U32(0).U32(static_cast<uint32_t>(track.sizes.size()));
    for (uint32_t size : track.sizes)
      b.U32(size);
    b.End();
    b.Begin("co64").U32(0).U32(static_cast<uint32_t>(track.chunks.size()));
    for (const Track::Chunk &chunk : track.chunks)
      b.U64(chunk.offset);
    b.End();
  }

  // Lengths in the table's form: how many samples in a row have the same value.
  static void WriteRuns(Box &b, const std::vector<int64_t> &values) {
    std::vector<std::pair<uint32_t, int64_t>> runs;
    for (int64_t v : values)
      if (!runs.empty() && runs.back().second == v)
        ++runs.back().first;
      else
        runs.push_back({1, v});
    b.U32(static_cast<uint32_t>(runs.size()));
    for (const auto &run : runs)
      b.U32(run.first).U32(static_cast<uint32_t>(run.second));
  }

  static void WriteMatrix(Box &b) {
    b.U32(0x10000).Zeros(12).U32(0x10000).Zeros(12).U32(0x40000000);
  }

  static void BeginTrack(Box &b, int id, unsigned width, unsigned height, uint64_t milliseconds,
                         uint32_t skip, uint32_t timescale, uint64_t duration, const char *kind) {
    b.Begin("trak");
    b.Begin("tkhd").U32(3).U32(0).U32(0).U32(id).U32(0).U32(static_cast<uint32_t>(milliseconds));
    b.Zeros(12).U16(kind[0] == 's' ? 0x100 : 0).U16(0);
    WriteMatrix(b);
    b.U32(width << 16).U32(height << 16).End();
    b.Begin("edts").Begin("elst").U32(0).U32(1);
    b.U32(static_cast<uint32_t>(milliseconds)).U32(skip).U32(0x10000).End().End();
    b.Begin("mdia");
    b.Begin("mdhd").U32(1 << 24).U64(0).U64(0).U32(timescale).U64(duration);
    b.U16(0x55C4).U16(0).End(); // no language
    b.Begin("hdlr").U32(0).U32(0).Text(kind).Zeros(13).End();
    b.Begin("minf");
    if (kind[0] == 's')
      b.Begin("smhd").Zeros(8).End();
    else
      b.Begin("vmhd").U32(1).Zeros(8).End();
    b.Begin("dinf").Begin("dref").U32(0).U32(1).Begin("url ").U32(1).End().End().End();
    b.Begin("stbl");
  }
  static void EndTrack(Box &b) { b.End().End().End().End(); }

  void WriteTables(Box &b, unsigned width, unsigned height, const std::vector<int64_t> &times,
                   uint32_t timescale, uint32_t soundRate, uint32_t priming) const {
    // In the order of decoding, which differs if the encoder looked ahead. Each frame is
    // decoded at the time of the frame that is shown in its place.
    std::vector<size_t> shown = m_order;
    std::sort(shown.begin(), shown.end());
    std::vector<int64_t> lengths, offsets;
    for (size_t i = 0; i < shown.size(); ++i) {
      const int64_t end = i + 1 < shown.size() ? times[shown[i + 1]] : times.back();
      lengths.push_back(end - times[shown[i]]);
      offsets.push_back(times[m_order[i]] - times[shown[i]]);
    }
    const int64_t duration = times.back() - times[shown[0]];
    const uint64_t milliseconds = duration * 1000 / timescale;

    b.Begin("moov");
    b.Begin("mvhd").U32(0).U32(0).U32(0).U32(1000).U32(static_cast<uint32_t>(milliseconds));
    b.U32(0x10000).U16(0x100).Zeros(10);
    WriteMatrix(b);
    b.Zeros(24).U32(3).End();

    BeginTrack(b, 1, width, height, milliseconds, 0, timescale, duration, "vide");
    b.Begin("stsd").U32(0).U32(1).Begin(m_hevc ? "hvc1" : "avc1").Zeros(6).U16(1).Zeros(16);
    b.U16(width).U16(height).U32(0x480000).U32(0x480000).U32(0).U16(1).Zeros(32);
    b.U16(24).U16(0xFFFF);
    WriteDecoderConfig(b);
    b.Begin("colr").Text("nclx").U16(1).U16(1).U16(1).U8(0).End(); // BT.709, limited range
    b.End().End();
    b.Begin("stts").U32(0);
    WriteRuns(b, lengths);
    b.End();
    if (shown != m_order) {
      b.Begin("ctts").U32(1 << 24);
      WriteRuns(b, offsets);
      b.End();
    }
    b.Begin("stss").U32(0).U32(static_cast<uint32_t>(std::count(m_keys.begin(), m_keys.end(), true)));
    for (size_t i = 0; i < m_keys.size(); ++i)
      if (m_keys[i])
        b.U32(static_cast<uint32_t>(i + 1));
    b.End();
    WriteSizes(b, m_video);
    EndTrack(b);

    if (!m_sound.sizes.empty()) {
      BeginTrack(b, 2, 0, 0, milliseconds, priming, soundRate, m_sound.sizes.size() * 1024ull,
                 "soun");
      b.Begin("stsd").U32(0).U32(1).Begin("mp4a").Zeros(6).U16(1).Zeros(8).U16(2).U16(16);
      b.U32(0).U32(soundRate << 16);
      // AAC-LC, stereo, 48 kHz
      b.Begin("esds").U32(0).U8(3).U8(25).U16(2).U8(0).U8(4).U8(17).U8(0x40).U8(0x15);
      b.U8(0).U16(0).U32(0).U32(0).U8(5).U8(2).U16(0x1190).U8(6).U8(1).U8(2).End();
      b.End().End();
      b.Begin("stts").U32(0).U32(1).U32(static_cast<uint32_t>(m_sound.sizes.size())).U32(1024);
      b.End();
      WriteSizes(b, m_sound);
      EndTrack(b);
    }
    b.End();
  }

  bool m_hevc = true;
  std::vector<char> m_buffer; // before the file that uses it
  std::ofstream m_file;
  uint64_t m_written = 0;
  size_t m_mdat = 0;
  std::vector<uint8_t> m_parameters[3];
  bool m_isKey = false;
  Track m_video, m_sound;
  const Track *m_last = nullptr;
  std::vector<size_t> m_order;
  std::vector<bool> m_keys;
};
