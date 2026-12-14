#pragma once

#include <algorithm>
#include <stdlib.h>

struct Mix {
  int level[3]; // Zero-based, from the top of each fader.
};

inline int mixScore(Mix mix) {
  return 70 + 20 * mix.level[0] + 25 * (mix.level[1] + mix.level[2]);
}

inline Mix mixAt(int index) {
  return Mix{{index / 16, (index / 4) % 4, index % 4}};
}

inline int moveDistance(Mix a, Mix b) {
  return abs(a.level[0] - b.level[0]) + abs(a.level[1] - b.level[1]) +
         abs(a.level[2] - b.level[2]);
}

inline int unchangedMask(Mix a, Mix b) {
  int mask = 0;
  for (int j = 0; j < 3; ++j)
    if (a.level[j] == b.level[j]) mask |= 1 << j;
  return mask;
}

inline bool subFadersClustered(Mix m) {
  // Nominal cap heights in mm above the bottom of the 60 mm travels.
  int lookback = 60 - 15 * m.level[0];
  int intervention = 60 - 20 * m.level[1];
  int filtering = 60 - 20 * m.level[2];
  int low = std::min({lookback, intervention, filtering});
  int high = std::max({lookback, intervention, filtering});
  return high - low <= 5;
}

inline Mix nearestMix(int target, Mix current, bool allChange) {
  if (target == 70) return mixAt(0);
  if (target == 300) return mixAt(79);
  Mix best = current;
  int bestGap = 1000, bestTravel = 1000;
  for (int i = 0; i < 80; ++i) {
    Mix candidate = mixAt(i);
    if (subFadersClustered(candidate)) continue;
    if (allChange && unchangedMask(candidate, current)) continue;
    int gap = abs(mixScore(candidate) - target);
    int travel = moveDistance(candidate, current);
    if (gap < bestGap || (gap == bestGap && travel < bestTravel)) {
      best = candidate;
      bestGap = gap;
      bestTravel = travel;
    }
  }
  return best;
}


struct MixHistory {
  int recent[4] = {-1, -1, -1, -1};

  void remember(Mix m) {
    int id = 16 * m.level[0] + 4 * m.level[1] + m.level[2];
    if (recent[0] == id) return;
    for (int j = 3; j > 0; --j) recent[j] = recent[j-1];
    recent[0] = id;
  }

  int repeatPenalty(int id) const {
    for (int j = 0; j < 4; ++j) if (recent[j] == id) return 4 - j;
    return 0;
  }
};

inline Mix anotherMix(int target, Mix current, const MixHistory &history, unsigned int draw) {
  if (target == 70 || target == 300) return nearestMix(target, current, false);
  int bestGap = abs(mixScore(nearestMix(target, current, true)) - target);
  int limit = bestGap <= 5 ? 10 : bestGap + 5;
  int bestRank = 2000, count = 0;
  int candidates[80];
  for (int id = 0; id < 80; ++id) {
    Mix m = mixAt(id);
    if (subFadersClustered(m)) continue;
    if (unchangedMask(m, current)) continue;
    int gap = abs(mixScore(m) - target);
    if (gap > limit) continue;
    int rank = history.repeatPenalty(id) * 256 + (gap <= 5 ? 0 : gap);
    if (rank < bestRank) { bestRank = rank; count = 0; }
    if (rank == bestRank) candidates[count++] = id;
  }
  return count ? mixAt(candidates[draw % count]) : current;
}
