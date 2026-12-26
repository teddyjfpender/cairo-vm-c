#ifndef STARKNET_0_14_4_H
#define STARKNET_0_14_4_H
/* Prices and limits of Starknet 0.14.4. Copy this file and change the numbers
 * for another protocol version. Include it in one C file. */
#include "engine.h"

/* Full price of each syscall, and of each item for the four that have items.
 * In the order of CvmSys. */
static const CvmPrice starknet_syscalls[] = {
    {91360, 0}, /* CallContract */
    {147120, 4850}, /* Deploy */
    {10000, 0}, /* EmitEvent */
    {10810, 0}, /* GetBlockHash */
    {10000, 0}, /* GetClassHashAt */
    {11240, 0}, /* GetExecutionInfo */
    {10000, 165137}, /* Keccak */
    {88660, 0}, /* LibraryCall */
    {168550, 4850}, /* MetaTxV0 */
    {10000, 0}, /* ReplaceClass */
    {42030, 0}, /* Secp256k1Add */
    {40500, 0}, /* Secp256k1GetPointFromX */
    {20470, 0}, /* Secp256k1GetXy */
    {8142650, 0}, /* Secp256k1Mul */
    {46950, 0}, /* Secp256k1New */
    {62490, 0}, /* Secp256r1Add */
    {53380, 0}, /* Secp256r1GetPointFromX */
    {20670, 0}, /* Secp256r1GetXy */
    {13510870, 0}, /* Secp256r1Mul */
    {59830, 0}, /* Secp256r1New */
    {12770, 600}, /* SendMessageToL1 */
    {839995, 0}, /* Sha256ProcessBlock */
    {2413810, 0}, /* Sha512ProcessBlock */
    {24070, 0}, /* StorageRead */
    {59970, 0}  /* StorageWrite */
};

typedef char starknet_syscalls_are_complete[
    sizeof starknet_syscalls/sizeof *starknet_syscalls == CVM_SYS_COUNT ? 1 : -1];

static const CvmRules starknet_0_14_4 = {
    starknet_syscalls, CVM_SYS_COUNT,
    10000,                      /* paid by compiled code before a syscall */
    10000,                      /* entry of a call */
    10000000000UL,              /* gas counter of a steps-metered call */
    {4050,                      /* pedersen */
     583,                       /* bitwise */
     4085,                      /* ec_op */
     491,                       /* poseidon */
     230,                       /* add_mod */
     604,                       /* mul_mod */
     3334},                     /* blake, CVM_NO_PRICE before 0.14.2 */
    50,                         /* call depth */
    50, 300, 3000,              /* event keys, event data, events */
    10,                         /* newest readable block hash */
    100, 3600,                  /* block number and time while validating */
    CVM_FORBIDDEN,              /* CallContract of __execute__ */
    CVM_FORBIDDEN,              /* Deploy while validating */
    CVM_FORBIDDEN               /* message to a felt that is no L1 address */
};
#endif
