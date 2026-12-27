# Classes of the tests

Both come from cairo-vm-c, which has their Cairo source and says how to build them.
`casm.py` makes from them what the C tests read. The hashes are of the unpacked files.

| File | Source there | SHA-256 |
| --- | --- | --- |
| `play.casm.json.gz` | `tests/starknet/` | `9577b58ff45527ae0806ebfd9b4c2a6562b35f830abdd4ef8fcd87c52c9f4486` |
| `account.casm.json.gz` | `examples/` | `64a10a73eddabe26e4771984979d50e1a280b8fb3ec77f4b4cab7f7c56fc4261` |

Play is a contract whose arguments are a script, so one class makes any tree of calls
with all 25 syscalls. Account validates a password, makes a list of calls, and has the
`transfer` of a fee token.
