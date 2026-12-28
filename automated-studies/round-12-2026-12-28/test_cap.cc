#include "policy.cc"

int main() {
    p.adjustmentCap = 256;
    assert(p.boundAdjustment(0) == 0);
    assert(p.boundAdjustment(255) == 255);
    assert(p.boundAdjustment(2048) == 256);
    assert(p.boundAdjustment(-2048) == -256);
    p.adjustmentCap = 4096;
    for (int score = -2048; score <= 2048; ++score)
        assert(p.boundAdjustment(score) == score);
    p.adjustmentCap = 0;
    assert(p.boundAdjustment(-9000) == -9000);
    puts("Signed clipping and placebo invariants passed.");
}
