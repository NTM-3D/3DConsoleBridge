// What the program makes of the card's status.
#include "CardStatus.h"

#include <cstdio>

namespace {
int g_failures = 0;
void Check(const char *name, int got, int expected) {
  g_failures += got != expected;
  printf("%s %s: %d, expected %d\n", got == expected ? "ok    " : "FAILED", name, got, expected);
}
} // namespace

int main() {
  Check("RGB in HD", SentAsBt601(0, 1920, 1080), 1);
  Check("YCbCr 4:2:2 720p", SentAsBt601(1, 1280, 720), 0);
  Check("YCbCr 4:4:4 1080p 3D", SentAsBt601(2, 1920, 2205), 0);
  Check("YCbCr 1080i", SentAsBt601(2, 1920, 540), 0);
  Check("YCbCr 480p", SentAsBt601(2, 720, 480), 1);
  Check("YCbCr 576p", SentAsBt601(2, 720, 576), 1);

  Check("low latency in 1080p", WantedLatency(0, 0, 1920, 1080, 59.94), 1);
  Check("low latency in 720p 3D", WantedLatency(0, 0, 1280, 1470, 60.0), 1);
  Check("low latency stays without a signal", WantedLatency(0, 1, 0, 0, 0.0), 1);
  Check("low latency waits for the rate", WantedLatency(0, 0, 1920, 1080, 0.0), 0);
  Check("tear-free in 1080p 3D", WantedLatency(0, 1, 1920, 2205, 0.0), 0);
  Check("tear-free at 120 Hz", WantedLatency(0, 1, 1280, 720, 120.0), 0);
  Check("the user's own setting stays", WantedLatency(2, 2, 1920, 2205, 24.0), 2);

  LinkErrors errors;
  const uint16_t first[3] = {5, 0, 7}, same[3] = {5, 0, 7}, more[3] = {6, 2, 7},
                 anew[3] = {1, 0, 0}, none[3] = {0xFFFF, 0xFFFF, 0xFFFF};
  Check("errors of the start", errors.Add(first), 0);
  Check("no new errors", errors.Add(same), 0);
  Check("new errors", errors.Add(more), 3);
  Check("counted anew", errors.Add(anew), 1);
  Check("no count", errors.Add(none), 0);

  printf("%s\n", g_failures ? "card_test FAILED" : "card_test passed");
  return g_failures != 0;
}
