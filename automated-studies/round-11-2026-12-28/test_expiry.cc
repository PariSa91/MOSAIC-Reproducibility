#include "policy.cc"

int main() {
    p.expiryFills = 4096;
    const unsigned idx = 30;
    p.exposures[idx] = 64;
    p.positives[idx] = 8;
    assert(p.evidenceReady(idx));
    p.lifeIntervals = 4096;
    assert(p.evidenceReady(idx));
    p.lifeIntervals = 8192;
    assert(!p.evidenceReady(idx));
    p.ageEvidence(idx);
    assert(p.exposures[idx] == 16 && p.positives[idx] == 2);
    assert(p.evidenceEpoch[idx] == 2 && p.ageUpdates == 1);
    p.ageEvidence(idx);
    assert(p.exposures[idx] == 16 && p.ageUpdates == 1);
    p.lifeIntervals = 4096 * 100;
    p.ageEvidence(idx);
    assert(p.exposures[idx] == 0 && p.positives[idx] == 0);
    p.expiryFills = 0;
    p.exposures[idx] = 32;
    p.positives[idx] = 4;
    assert(p.evidenceReady(idx));
    puts("Expiry and permanent-gate checks passed.");
}
