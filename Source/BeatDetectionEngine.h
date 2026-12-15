#pragma once
#include "Model.h"
#include <numeric>
inline void detectBeat(const Audio &a, Project &p) {
    std::vector<double> onset;
    double last = 0;
    for (size_t i = 0; i < size_t(a.length() * 100); i++) {
        double energy = 0;
        for (size_t j = i * a.rate / 100; j < (i + 1) * a.rate / 100; j++)
            energy += std::abs(a.stereo[j * 2]) + std::abs(a.stereo[j * 2 + 1]);
        energy = sqrt(energy);
        onset.push_back(std::max(0., energy - last));
        last = energy;
    }
    int period = 0;
    double best = .12;
    double norm = std::inner_product(onset.begin(), onset.end(), onset.begin(), 0.);
    for (int lag = 30; lag <= 100 && lag * 4 < int(onset.size()); lag++) {
        double score = 0;
        for (size_t i = lag; i < onset.size(); i++)
            score += onset[i] * onset[i - lag];
        score /= norm + 1e-10;
        score *= 1 - .15 * std::abs(log(lag / 50.));
        if (score > best) {
            period = lag;
            best = score;
        }
    }
    if (!period)
        return;
    p.bpm = 6000. / period;
    best = 0;
    for (int i = 0; i < period; i++) {
        double score = 0;
        for (size_t j = i; j < onset.size(); j += period)
            score += onset[j];
        if (score > best) {
            best = score;
            p.offset = i * .01;
        }
    }
    // Infer meter only from a recurring accent.
    for (int m : {3, 4}) {
        if (onset.size() < size_t(4 * m * period))
            continue;
        std::vector<double> accents(m);
        int beat = 0;
        for (size_t j = size_t(p.offset * 100 + .5); j < onset.size(); j += period)
            accents[beat++ % m] += onset[j];
        std::sort(accents.rbegin(), accents.rend());
        if (accents[0] > 1.45 * accents[1] && accents[1] > 0)
            p.meter = m;
    }
}
