-- Extracts of CairoVM/Builtins/Ecdsa.lean, made by extract.py. Not a module.

def keyVector : Felt := 0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca

def sigVector : Signature :=
  ⟨0x411494b501a98abd8262b0da1351e17899a0c4ef23dd2f96fec5ba847310b20,
   0x405c3191ab3883ef2b763af35bc5f5d15b3b4e99461d70e84c654a351a7c81b⟩

#guard (verify keyVector 2 sigVector).toOption == some true

#guard (verify keyVector 3 sigVector).toOption == some false

