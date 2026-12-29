#pragma once

#include <cstdint>

// How the two eyes are arranged inside a captured frame.
// The values are shared with the shader (InputMode).
enum class StereoLayout { Mono = 0, FramePacking = 1, SideBySide = 2, TopAndBottom = 3 };

const char *StereoLayoutName(StereoLayout layout);

// Recognises the 3D layout of the captured picture from its content.
//
// The input is a small greyscale copy of the frame. HDMI frame packing puts a
// blank band of 1/49 of the height between the eyes (45 of 2205 lines, 30 of
// 1470), and that ratio survives the capture card scaling the frame to 1080p.
// 294 rows make the band exactly 6 rows and each eye exactly 144.
class StereoDetector {
public:
  static constexpr int kWidth = 192;
  static constexpr int kHeight = 294;

  // Forget the history. `initial` is what to report until content says otherwise.
  void Reset(StereoLayout initial = StereoLayout::Mono);

  // Feed one luma image (kWidth * kHeight bytes, no padding), about 10 a second.
  StereoLayout Update(const uint8_t *luma);

  StereoLayout Current() const { return m_current; }

private:
  // Returns false when the picture has too little detail to judge.
  bool Classify(const uint8_t *luma, StereoLayout &out) const;

  StereoLayout m_current = StereoLayout::Mono;
  StereoLayout m_candidate = StereoLayout::Mono;
  int m_votes = 0;
};
