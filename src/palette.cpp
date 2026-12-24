#include "palette.h"
#include <algorithm>

Palette kmeansPalette(const uint8_t *art) {
  constexpr int K = 5, N = ART * ART;
  static const int SEED[K] = {650, 522, 275, 315, 867};  // numpy default_rng(0).choice(1024, 5)
  float c[K][3];
  for (int j = 0; j < K; j++)
    for (int k = 0; k < 3; k++) c[j][k] = art[SEED[j] * 3 + k];

  for (int it = 0; it < 12; it++) {
    uint32_t sum[K][3] = {}, cnt[K] = {};
    for (int i = 0; i < N; i++) {
      const uint8_t *p = art + i * 3;
      int best = 0;
      float bd = 1e12f;
      for (int j = 0; j < K; j++) {
        float a = p[0] - c[j][0], b = p[1] - c[j][1], d = p[2] - c[j][2];
        float q = a * a + b * b + d * d;
        if (q < bd) bd = q, best = j;
      }
      cnt[best]++;
      for (int k = 0; k < 3; k++) sum[best][k] += p[k];
    }
    for (int j = 0; j < K; j++)
      if (cnt[j])
        for (int k = 0; k < 3; k++) c[j][k] = (float)sum[j][k] / cnt[j];
  }

  // Dark colors crush to black on LED panels: lift them.
  int order[K] = {0, 1, 2, 3, 4};
  float lum[K];
  for (int j = 0; j < K; j++) {
    float mx = std::max({c[j][0], c[j][1], c[j][2], 1.0f});
    if (mx < 80) for (float &q : c[j]) q *= 80 / mx;
    lum[j] = 0.299f * c[j][0] + 0.587f * c[j][1] + 0.114f * c[j][2];
  }
  std::stable_sort(order, order + K, [&](int a, int b) { return lum[a] < lum[b]; });
  Palette p;
  p.n = K;
  for (int j = 0; j < K; j++)
    for (int k = 0; k < 3; k++) p.c[j][k] = c[order[j]][k];
  return p;
}
