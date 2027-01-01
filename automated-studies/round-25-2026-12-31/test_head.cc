#include "policy.cc"

int main() {
    p.fillTimed = true;
    p.fillService = 100;
    p.fillIsolated = 8;
    typed_head_timing(64, 15);
    p.raceMode = 11;
    p.voteBlock(0, 1, true);
    assert(p.creditBlocks[0].total == 3);
    assert(p.headLabels == 1 && p.headOnlyLabels == 1);
    p.raceMode = 12;
    p.voteBlock(1, -1, true);
    assert(p.creditBlocks[1].total == 1);
    typed_head_timing(16, 16);
    p.voteBlock(1, 1, true);
    assert(p.creditBlocks[1].total == 3);
    p.voteBlock(1, 1, false);
    assert(p.creditBlocks[1].total == 4);
    p.fillTimed = false;
    p.voteBlock(1, 1, true);
    assert(p.creditBlocks[1].total == 5);
    assert(p.headLabelCycles == 144 && p.headOnlyLabelCycles == 46);
    p.raceWrites = p.blockUpdates;  // Direct test calls bypass the caller that records a write.
}
