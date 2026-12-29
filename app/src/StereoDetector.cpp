#include "StereoDetector.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {
constexpr int W = StereoDetector::kWidth;
constexpr int H = StereoDetector::kHeight;
constexpr int kBlock = 8;

constexpr float kMinBlockStdDev = 5.0f;  // below this a block has no usable detail
constexpr int kMinTexturedBlocks = 8;    // below this the whole picture is undecidable
constexpr float kMinCorrelation = 0.8f;
constexpr float kMaxMeanDifference = 25.0f;

struct View {
  const uint8_t *origin;
  int width;
  int height;
};

struct MatchResult {
  int textured = 0;
  float score = 0.0f; // share of textured blocks that exist in both views
};

void BlockStats(const uint8_t *p, float &mean, float &stdDev) {
  int sum = 0, sumSq = 0;
  for (int y = 0; y < kBlock; ++y)
    for (int x = 0; x < kBlock; ++x) {
      const int v = p[y * W + x];
      sum += v;
      sumSq += v * v;
    }
  constexpr float n = kBlock * kBlock;
  mean = sum / n;
  stdDev = std::sqrt(std::max(0.0f, sumSq / n - mean * mean));
}

// Compares two views block by block. The eyes of a stereo pair differ only by
// small horizontal shifts, so each block is searched for along its own row.
// `rowOffset` misaligns the views on purpose, to measure how well unrelated
// parts of this picture match each other.
MatchResult MatchViews(const View &a, const View &b, int maxDisparity, int rowOffset) {
  MatchResult result;
  int matched = 0;
  for (int y = 0; y + kBlock <= a.height; y += kBlock) {
    const int by = (y + rowOffset) % (b.height - kBlock + 1);
    for (int x = 0; x + kBlock <= a.width; x += kBlock) {
      const uint8_t *pa = a.origin + y * W + x;
      float meanA, devA, meanB, devB;
      BlockStats(pa, meanA, devA);
      BlockStats(b.origin + by * W + x, meanB, devB);
      if (std::max(devA, devB) < kMinBlockStdDev)
        continue;
      ++result.textured;
      if (devA < 1.0f)
        continue; // detail in one view only

      for (int d = 0; d <= 2 * maxDisparity; ++d) {
        const int bx = x + ((d & 1) ? (d + 1) / 2 : -d / 2); // 0, 1, -1, 2, -2, ...
        if (bx < 0 || bx + kBlock > b.width)
          continue;
        const uint8_t *pb = b.origin + by * W + bx;
        BlockStats(pb, meanB, devB);
        if (devB < 1.0f || std::abs(meanA - meanB) > kMaxMeanDifference)
          continue;
        int cross = 0;
        for (int j = 0; j < kBlock; ++j)
          for (int i = 0; i < kBlock; ++i)
            cross += pa[j * W + i] * pb[j * W + i];
        const float covariance = cross / float(kBlock * kBlock) - meanA * meanB;
        if (covariance >= kMinCorrelation * devA * devB) {
          ++matched;
          break;
        }
      }
    }
  }
  if (result.textured > 0)
    result.score = float(matched) / result.textured;
  return result;
}

// The band between frame-packed eyes is one flat colour. Its outermost rows are
// skipped because scaling blends them with the picture.
bool HasFramePackingBand(const uint8_t *luma) {
  int lo = 255, hi = 0;
  for (int y = 145; y <= 148; ++y)
    for (int x = 2; x < W - 2; ++x) {
      lo = std::min<int>(lo, luma[y * W + x]);
      hi = std::max<int>(hi, luma[y * W + x]);
    }
  return hi - lo <= 12;
}

// Without a band as evidence, the halves have to match clearly better than the
// picture matches itself at a wrong offset.
bool HalvesAreStereo(const View &a, const View &b, int maxDisparity, bool current,
                     int &textured) {
  const MatchResult aligned = MatchViews(a, b, maxDisparity, 0);
  textured = aligned.textured;
  if (aligned.score < (current ? 0.4f : 0.55f))
    return false;
  return aligned.score - MatchViews(a, b, maxDisparity, 20).score >= (current ? 0.1f : 0.3f);
}

int VotesNeeded(StereoLayout from, StereoLayout to) {
  // The band makes frame packing a safe call; the others need more proof.
  if (to == StereoLayout::FramePacking)
    return 2;
  if (from == StereoLayout::FramePacking && to == StereoLayout::Mono)
    return 3;
  return 8;
}
} // namespace

const char *StereoLayoutName(StereoLayout layout) {
  switch (layout) {
  case StereoLayout::FramePacking: return "Frame Packing";
  case StereoLayout::SideBySide:   return "Half SBS";
  case StereoLayout::TopAndBottom: return "Half TAB";
  default:                         return "2D";
  }
}

void StereoDetector::Reset(StereoLayout initial) {
  m_current = m_candidate = initial;
  m_votes = 0;
}

bool StereoDetector::Classify(const uint8_t *luma, StereoLayout &out) const {
  if (HasFramePackingBand(luma)) {
    const MatchResult m =
        MatchViews({luma, W, 144}, {luma + 150 * W, W, 144}, 16, 0);
    if (m.textured < kMinTexturedBlocks)
      return false;
    if (m.score >= (m_current == StereoLayout::FramePacking ? 0.35f : 0.6f)) {
      out = StereoLayout::FramePacking;
      return true;
    }
  }

  int textured = 0;
  if (HalvesAreStereo({luma, W / 2, H}, {luma + W / 2, W / 2, H}, 5,
                      m_current == StereoLayout::SideBySide, textured)) {
    if (textured < kMinTexturedBlocks)
      return false;
    out = StereoLayout::SideBySide;
    return true;
  }
  if (textured < kMinTexturedBlocks)
    return false;
  if (HalvesAreStereo({luma, W, H / 2}, {luma + (H / 2) * W, W, H / 2}, 10,
                      m_current == StereoLayout::TopAndBottom, textured)) {
    out = StereoLayout::TopAndBottom;
    return true;
  }
  out = StereoLayout::Mono;
  return true;
}

StereoLayout StereoDetector::Update(const uint8_t *luma) {
  StereoLayout seen;
  if (!Classify(luma, seen))
    return m_current; // black or empty screen: keep what we had

  if (seen == m_current) {
    m_votes = 0;
    return m_current;
  }
  if (seen != m_candidate || m_votes == 0) {
    m_candidate = seen;
    m_votes = 0;
  }
  if (++m_votes >= VotesNeeded(m_current, seen)) {
    m_current = seen;
    m_votes = 0;
  }
  return m_current;
}
