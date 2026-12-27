# Skip empty carry chains in field corrections

Idea: Use the low word to decide whether a correction by a small multiple of the Cairo modulus needs to touch either middle word. Retain all carries and borrows when it does. This applies to public VM additions and the residues used by the hash and curve builtins.
Prediction: At least 0.5% fewer instructions in the tuned mix. I expect the greatest reductions in Poseidon, Pedersen and signature calls, and smaller reductions in ordinary arithmetic. The addition part alone has already been tried in #14. The combined change has not yet been measured.
Result: Seed 0xc3138175 against 088f488 on x86-64 passed files and both scores. GCC 14 saved 2.39–2.41% tuned and 0.92–0.93% portable instructions across three draws. Clang 19 passed budgets. GCC 14 exceeded six stored gas limits, also reproduced with the unchanged base as both sides.
Reason: Corrections usually stop at the first word. Tuned GCC instructions fell 4.5% for Poseidon, 3.6% for signature, 3.0% for Pedersen and 0.8% for arithmetic on the first draw. Each of the six local budget misses matched or improved on the unchanged build. CI checks the repository toolchains.
