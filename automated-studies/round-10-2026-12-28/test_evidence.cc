#include "policy.cc"

int main() {
    p.lifeMode = 3;
    p.lifeWeight = 16;
    p.evidenceMode = 1;
    p.sets[0].fills = 8;
    Line line{};
    line.born = 8;
    line.key = 5;
    auto slot = p.lifeIndex(5, p.lifeBucket(2));
    p.life[slot] = 200;
    assert(p.lifePenalty(0, line) == 0);
    p.exposures[slot] = 32;
    p.positives[slot] = 3;
    assert(p.lifePenalty(0, line) == 0);
    p.positives[slot] = 4;
    assert(p.lifePenalty(0, line) == 16 * 72);
    p.evidenceMode = 2;
    p.pooledAge[1] = 180;
    assert(p.lifePenalty(0, line) == 16 * 20);
    p.evidenceMode = 0;
    assert(p.lifePenalty(0, line) == 16 * 72);
    p.lifeMode = 0;
    assert(p.lifePenalty(0, line) == 0);
    puts("All evidence-gate and zero-feedback assertions passed.");
}
