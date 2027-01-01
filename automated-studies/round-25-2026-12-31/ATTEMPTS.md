# Attempts retained

- Verified the Round 24 archive SHA-256 inventory before using its checkpoint.
- The first direct-vote unit-test harness triggered the production exit reporter's write/label accounting assertion. Its raw output is in unit-first-attempt.log. The corrected harness records the write count normally supplied by the caller. The production logic was not changed to pass the test.
- The first three planned confirmation trace sources verified. CF fallback was not needed.
- No replay and no policy-generation inference. No model checkpoint, prompt or response exists for this round.
- The original Round 24 archive and all prior scores are retained byte-for-byte as the parent checkpoint.
- The freeze retains an ambiguous phrase about address translation. The lookup uses the translated physical line address throughout, as implemented before selection.
