/* Starknet 0.14.4 os_constants, blockifier-v0.21.0-rc.1. The two lists are the
 * account classes that see another transaction than the rest: CvmCode.shown. */
static const Felt v1_bound_accounts_cairo1[] = {
    {{0xd48e6b6a9d1f2003UL,0x1089f80811cd6acaUL,0x257f02b1ccdf4d9dUL,0x1a736d6ed154502UL}},
    {{0x46171fbc80077a48UL,0x7ceb64a6172d5ecUL,0x58c6c8da558ec18aUL,0x737ee2f87ce571aUL}},
    {{0xdd79dc37a9d3645cUL,0x470e2fe19c54970UL,0xbd02c77cd7552728UL,0x5400e90f7e0ae78UL}},
    {{0xa46cfda6f028c755UL,0x83177841f7388f74UL,0x6bb9c525e6853e54UL,0x4c6d6cf894f8bc9UL}},
    {{0x251a71bbb0507fcbUL,0x627254016c28f118UL,0x7601a1e7725453UL,0x1c0bb51e2ce73dcUL}},
    {{0xc26e01120c69ee49UL,0x8308e8c745212480UL,0x818c2c309d71f195UL,0x251830adc3d8b4dUL}},
    {{0x17c1c2243c7a06e5UL,0xc8a8752f00ea7765UL,0x5b83b7a06dcdef70UL,0x251cac7b2f45d25UL}},
};
static const Felt data_gas_accounts[] = {
    {{0xd1e19630716174bcUL,0xaa1fc506fc1e7fb3UL,0xe15a46648e8914c6UL,0x2c8c7e6fbcfb3e8UL}},
    {{0xc83325d4da7e6253UL,0x5e81ef734b558f03UL,0xdc1e7559020a3a82UL,0x816dd0297efc55UL}},
    {{0xbec588f71dc1a5c3UL,0x1c5e13122a731e02UL,0x9df3e9d04e154009UL,0x41bf1e71792aecbUL}},
    {{0x1ddbc77be1651a70UL,0xb43b9758d9d30f28UL,0x20055c617a83a5a0UL,0x6d612cac7690e66UL}},
};
#define V1_BOUND_MAX_TIP 0x746a5288000UL
/* os_constants.builtin_gas_costs and the Blake opcode, as compiled code reads them. */
static const CvmBuiltinPrices builtin_prices = {4050, 583, 4085, 491, 230, 604, 3334};
/* Prices of the syscalls come from the OS resources in fee.c. In the order of CvmSys. */
static const BfSyscall priced[] = {
    BF_SYS_CALL_CONTRACT, BF_SYS_DEPLOY, BF_SYS_EMIT_EVENT, BF_SYS_GET_BLOCK_HASH,
    BF_SYS_GET_CLASS_HASH_AT, BF_SYS_GET_EXECUTION_INFO, BF_SYS_KECCAK, BF_SYS_LIBRARY_CALL,
    BF_SYS_META_TX_V0, BF_SYS_REPLACE_CLASS,
    BF_SYS_SECP256K1_ADD, BF_SYS_SECP256K1_GET_POINT_FROM_X, BF_SYS_SECP256K1_GET_XY,
    BF_SYS_SECP256K1_MUL, BF_SYS_SECP256K1_NEW,
    BF_SYS_SECP256R1_ADD, BF_SYS_SECP256R1_GET_POINT_FROM_X, BF_SYS_SECP256R1_GET_XY,
    BF_SYS_SECP256R1_MUL, BF_SYS_SECP256R1_NEW,
    BF_SYS_SEND_MESSAGE_TO_L1, BF_SYS_SHA256_PROCESS_BLOCK, BF_SYS_SHA512_PROCESS_BLOCK,
    BF_SYS_STORAGE_READ, BF_SYS_STORAGE_WRITE
};
/* A library with a new syscall does not compile here until it has a price. */
typedef char every_syscall_has_a_price[sizeof priced/sizeof *priced == CVM_SYS_COUNT ? 1 : -1];
