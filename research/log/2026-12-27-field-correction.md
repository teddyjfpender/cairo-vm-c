# Skip empty carry chains in field corrections

Idea: Use the low word to decide whether a correction by a small multiple of the Cairo modulus needs to touch either middle word. Retain all carries and borrows when it does. This applies to public VM additions and the residues used by the hash and curve builtins.
Prediction: At least 0.5% fewer instructions in the tuned mix. I expect the greatest reductions in Poseidon, Pedersen and signature calls, and smaller reductions in ordinary arithmetic. The addition part alone has already been tried in #14. The combined change has not yet been measured.
Result: open
Reason: open
