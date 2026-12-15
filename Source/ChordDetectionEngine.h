#pragma once
#include "Model.h"
#include <numeric>
inline ChordBlock classify(Profile x, int bass) {
    ChordBlock c;
    double norm = sqrt(std::inner_product(x.begin(), x.end(), x.begin(), 0.));
    if (norm < 1e-6)
        return c;
    for (double &v : x)
        v /= norm;
    double best = .79;
    for (int r = 0; r < 12; r++)
        for (int t = 0; t < int(types.size()); t++) {
            auto &shape = types[t].intervals;
            // Require a supporting bass for ambiguous seventh shells.
            bool shell = t >= 18 && t <= 19;
            if (shell && (r != bass || x[(r + 7) % 12] >= .102))
                continue;
            double sum = 0, weak = 1;
            for (int n : shape) {
                double w = x[(r + n) % 12];
                sum += w;
                weak = std::min(weak, w);
            }
            if (weak < (shell ? .15 : .102))
                continue;
            double score =
                sum / sqrt(double(shape.size())) - .017 * (shape.size() - 3) + (r == bass ? .035 : 0);
            if (score > best) {
                best = score;
                c.root = r;
                c.type = t;
                c.bass = bass;
                c.confidence = std::clamp((score - .72) / .31, 0., 1.);
            }
        }
    return c;
}
