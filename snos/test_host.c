/* Reuse the serial oracle's independent chronological encoder, as in
 * blockifier/oracle/profile.c. Run from blockifier/ with both CASM fixtures. */
#define main bf_fixture_main
#include "../blockifier/test_parallel.c"
#undef main
#include "host_json.h"
#include <json-c/json.h>

enum { N = 12, CAP = 1024 * 1024 };
static SnosExpected expected[N];

static void record(void *ctx, size_t index, const BfReceipt *r)
{
    CHECK(index < N);
    expected[index] = (SnosExpected){r->hash, r->bill.fee, r->status};
    receipt(ctx, index, r);
}

static void encode(World *w, const SnosCapture *view, Trace *t)
{
    w->trace = t;
    CHECK(view->count == N && view->nraw && view->nos && view->nwrites);
    for (size_t i = 0; i < view->count; ++i) {
        const SnosExecution *tx = view->transactions + i;
        receipt(w, i, &tx->receipt);
        if (tx->receipt.status == BF_REVERTED) revert(w, i, tx->failure);
        else CHECK(!tx->failure);
    }
    for (size_t i = 0; i < view->nraw; ++i) {
        const SnosRead *v = view->raw_reads + i;
        CHECK(capture(w, v->space, &v->address, v->space == BF_STORAGE ? &v->key : NULL,
                      &v->value, &v->value));
    }
    for (size_t i = 0; i < view->nos; ++i) {
        const SnosRead *v = view->os_reads + i;
        CHECK(reads(w, v->space, &v->address, v->space == BF_STORAGE ? &v->key : NULL,
                    &v->value, &v->value));
    }
    for (size_t i = 0; i < view->nwrites; ++i) {
        const SnosWrite *v = view->writes + i;
        CHECK(diff(w, v->space, &v->address, v->space == BF_STORAGE ? &v->key : NULL,
                   &v->before, &v->after));
    }
    for (size_t i = 0; i < view->nwrites; ++i) {
        const SnosWrite *v = view->writes + i;
        CHECK(compressed(w, v->space, &v->compressed_address,
                         v->space == BF_STORAGE ? &v->compressed_key : NULL,
                         &v->before, &v->after));
    }
}

static void check_empty(const SnosCapture *v)
{
    CHECK(!v->transactions && !v->raw_reads && !v->os_reads && !v->writes);
    CHECK(!v->count && !v->nraw && !v->nos && !v->nwrites && !v->bytes);
}

/* Synthetic receipts here exercise the decoder and effect comparisons.
 * The independent execution comparison below uses the actual CASM fixtures. */
static void test_decode(void *arena)
{
    static const char block_json[] =
        "{\"starknet_version\":\"0.14.4\",\"block_number\":100,\"timestamp\":123,"
        "\"sequencer_address\":\"0x190\",\"l1_da_mode\":\"BLOB\","
        "\"l1_gas_price\":{\"price_in_fri\":\"0xa\",\"price_in_wei\":\"0xb\"},"
        "\"l2_gas_price\":{\"price_in_fri\":\"0xc\",\"price_in_wei\":\"0xd\"},"
        "\"l1_data_gas_price\":{\"price_in_fri\":\"0xe\",\"price_in_wei\":\"0xf\"}}";
    static const char pair_json[] =
        "[{\"transaction\":{\"version\":\"0x3\",\"type\":\"INVOKE\","
        "\"signature\":[\"0x4\"],\"calldata\":[\"0x5\"],\"sender_address\":\"0x10\","
        "\"nonce\":\"0x1\",\"tip\":\"0x2\",\"nonce_data_availability_mode\":\"L1\","
        "\"fee_data_availability_mode\":\"L1\",\"account_deployment_data\":[],"
        "\"paymaster_data\":[],\"resource_bounds\":{"
        "\"l1_gas\":{\"max_amount\":\"0x1\",\"max_price_per_unit\":\"0x4\"},"
        "\"l2_gas\":{\"max_amount\":\"0x2\",\"max_price_per_unit\":\"0x5\"},"
        "\"l1_data_gas\":{\"max_amount\":\"0x3\",\"max_price_per_unit\":\"0x6\"}}},"
        "\"receipt\":{\"type\":\"INVOKE\",\"execution_status\":\"SUCCEEDED\","
        "\"actual_fee\":{\"amount\":\"0x11\",\"unit\":\"FRI\"},"
        "\"execution_resources\":{\"l1_gas\":1,\"l2_gas\":2,\"l1_data_gas\":3},"
        "\"events\":[{\"from_address\":\"0x10\",\"keys\":[],\"data\":[\"0x5\"]}],"
        "\"messages_sent\":[{\"from_address\":\"0x10\",\"to_address\":\"0x20\","
        "\"payload\":[\"0x4\"]}]}}]";
    SnosInput s = {.block = json_tokener_parse(block_json),
                   .transactions = json_tokener_parse(pair_json), .count = 1,
                   .height = 100, .historical_hash = number(90)};
    CHECK(s.block && s.transactions);
    json_object *pair = json_object_array_get_idx(s.transactions, 0);
    json_object *receipt_json = json_object_object_get(pair, "receipt");
    json_object *tx = json_object_object_get(pair, "transaction");
    Felt id, hash, zero = number(0), sig = number(4), arg = number(5);
    BfTx t = {
        .version = 3, .sender = number(16), .nonce = number(1), .tip = 2,
        .bounds = {1, 2, 3}, .max_prices = {number(4), number(5), number(6)},
        .signature = &sig, .signature_len = 1, .calldata = &arg, .calldata_len = 1
    };
    CHECK(felt_parse(&id, "0x534e5f4d41494e"));
    SnosDecoded d;
    size_t index;
    char hex[FELT_HEX_SIZE];
    const char *names[] = {"INVOKE", "DECLARE", "DEPLOY_ACCOUNT"};
    for (size_t n = 0; n < 3; ++n) {
        t.kind = n == 0 ? BF_INVOKE : n == 1 ? BF_DECLARE : BF_DEPLOY_ACCOUNT;
        json_object_object_add(tx, "type", json_object_new_string(names[n]));
        json_object_object_add(receipt_json, "type", json_object_new_string(names[n]));
        if (n == 1) {
            t.class_hash = number(9);
            t.compiled_class_hash = number(10);
            t.calldata = NULL;
            t.calldata_len = 0;
            json_object_object_del(tx, "calldata");
            json_object_object_add(tx, "class_hash", json_object_new_string("0x9"));
            json_object_object_add(tx, "compiled_class_hash", json_object_new_string("0xa"));
        }
        if (n == 2) {
            t.compiled_class_hash = zero;
            t.salt = number(7);
            t.calldata = &arg;
            t.calldata_len = 1;
            CHECK(bf_contract_address(&t.sender, &zero, &t.salt, &t.class_hash, &arg, 1));
            felt_hex(hex, &t.sender);
            json_object_object_del(tx, "sender_address");
            json_object_object_del(tx, "account_deployment_data");
            json_object_object_del(tx, "compiled_class_hash");
            json_object_object_add(tx, "contract_address_salt", json_object_new_string("0x7"));
            json_object_object_add(tx, "constructor_calldata", json_tokener_parse("[\"0x5\"]"));
            json_object_object_add(receipt_json, "contract_address", json_object_new_string(hex));
        }
        CHECK(bf_tx_hash(&hash, &t, &id));
        felt_hex(hex, &hash);
        json_object_object_add(receipt_json, "transaction_hash", json_object_new_string(hex));
        CHECK(!snos_host_decode(&s, arena, CAP, &d, &index));
        CHECK(index == 1 && d.request.count == 1 && d.request.block->blob);
        CHECK(d.request.block->strk_prices.data.limb[0] == 14);
        CHECK(d.request.block->eth_prices.l2.limb[0] == 13);
        CHECK(same(&d.request.inputs[0].tx.sender, &t.sender));
        CHECK(same(&d.request.inputs[0].tx.signature[0], &sig));
        CHECK(same(&d.request.expected[0].hash, &hash));
        CHECK(snos_host_decode(&s, arena, d.bytes - 1, &d, &index));
        CHECK(!d.bytes && !d.request.inputs);
        json_object_object_add(receipt_json, "transaction_hash", json_object_new_string("0x0"));
        CHECK(snos_host_decode(&s, arena, CAP, &d, &index) && !index);
        json_object_object_add(receipt_json, "transaction_hash", json_object_new_string(hex));
        if (n == 0) {
            BfEvent event = {.contract = number(16), .data = &arg, .ndata = 1};
            BfMessage msg = {.from = number(16), .to = number(32), .payload = &sig, .count = 1};
            SnosExecution item = {.receipt = {.hash = hash, .status = BF_INCLUDED,
                .bill = {.fee = number(17), .gas = {1, 2, 3}}, .events = &event, .nevents = 1,
                .messages = &msg, .nmessages = 1}};
            SnosCapture view = {.transactions = &item, .count = 1};
            CHECK(!snos_host_check_receipts(&s, &view, NULL));
            json_object_object_add(receipt_json, "type", json_object_new_string("DEPLOY_ACCOUNT"));
            CHECK(snos_host_check_receipts(&s, &view, NULL));
            json_object_object_add(receipt_json, "type", json_object_new_string("INVOKE"));
            json_object_object_add(receipt_json, "revert_reason", json_object_new_string("panic"));
            CHECK(snos_host_check_receipts(&s, &view, NULL));
            json_object_object_add(receipt_json, "execution_status", json_object_new_string("REVERTED"));
            item.receipt.status = BF_REVERTED;
            CHECK(snos_host_check_receipts(&s, &view, NULL));
            BfFailure failure = {.text = "panic", .length = 5};
            item.failure = &failure;
            CHECK(!snos_host_check_receipts(&s, &view, NULL));
            failure.text = "other";
            CHECK(snos_host_check_receipts(&s, &view, NULL));
            failure.text = "panic";
            json_object_object_add(receipt_json, "revert_reason", json_object_new_string_len("panic\0", 6));
            CHECK(snos_host_check_receipts(&s, &view, NULL));
            json_object_object_del(receipt_json, "revert_reason");
            CHECK(snos_host_check_receipts(&s, &view, NULL));
            item.failure = NULL;
            item.receipt.status = BF_INCLUDED;
            json_object_object_add(receipt_json, "execution_status", json_object_new_string("SUCCEEDED"));
            CHECK(!snos_host_check_receipts(&s, &view, NULL));
            event.ndata = 0;
            CHECK(snos_host_check_receipts(&s, &view, NULL));
            event.ndata = 1;
            msg.to = number(31);
            CHECK(snos_host_check_receipts(&s, &view, NULL));
            msg.to = number(32);
            item.receipt.bill.gas.data++;
            CHECK(snos_host_check_receipts(&s, &view, NULL));
        }
    }
    json_object_object_add(tx, "proof_facts", json_tokener_parse("[\"0x1\"]"));
    CHECK(snos_host_decode(&s, arena, CAP, &d, NULL));
    json_object_object_del(tx, "proof_facts");
    json_object_object_add(tx, "tip", json_object_new_string("0x10000000000000000"));
    CHECK(snos_host_decode(&s, arena, CAP, &d, NULL));
    json_object_object_add(tx, "tip", json_object_new_string("0x2"));
    CHECK(!snos_host_decode(&s, arena, CAP, &d, NULL));
    json_object_put(s.transactions);
    json_object_put(s.block);
    CHECK(same(&d.request.inputs[0].tx.calldata[0], &arg));
    CHECK(same(d.request.old_hash, &s.historical_hash));
    puts("Checked V3 decode, receipt effects, changed hashes, limits and detached lifetimes");
}

static void test_diff(void)
{
    static const char json[] =
        "{\"storage_diffs\":[{\"address\":\"0xb\",\"storage_entries\":["
        "{\"key\":\"0x1\",\"value\":\"0x2\"},{\"key\":\"0x0\",\"value\":\"0x3\"}]}],"
        "\"nonces\":[{\"contract_address\":\"0xb\",\"nonce\":\"0x4\"}],"
        "\"deployed_contracts\":[{\"address\":\"0xd\",\"class_hash\":\"0x5\"}],"
        "\"replaced_classes\":[{\"contract_address\":\"0xe\",\"class_hash\":\"0x6\"}],"
        "\"declared_classes\":[{\"class_hash\":\"0xf\",\"compiled_class_hash\":\"0x7\"}],"
        "\"migrated_compiled_classes\":[{\"class_hash\":\"0x10\",\"compiled_class_hash\":\"0x8\"}],"
        "\"deprecated_declared_classes\":[]}";
    SnosInput s = {.state_diff = json_tokener_parse(json), .count = 1};
    SnosWrite rows[] = {
        {.space = BF_STORAGE, .address = number(11), .after = number(3)},
        {.space = BF_NONCE, .address = number(11), .after = number(4)},
        {.space = BF_COMPILED_HASH, .address = number(15), .after = number(7)},
        {.space = BF_STORAGE, .address = number(11), .key = number(1), .after = number(2)},
        {.space = BF_CLASS_HASH, .address = number(13), .after = number(5)},
        {.space = BF_CLASS_HASH, .address = number(14), .before = number(1), .after = number(6)},
        {.space = BF_COMPILED_HASH, .address = number(16), .before = number(1), .after = number(8)},
        {.space = BF_DECLARED, .address = number(15), .after = number(1)}
    };
    BfCall calls[] = {
        {.kind = CVM_EXTERNAL, .parent = BF_ROOT, .phase = BF_EXECUTE},
        {.kind = CVM_CONSTRUCTOR, .parent = 0, .phase = BF_EXECUTE,
         .contract = number(13), .class_hash = number(5)},
        {.kind = CVM_CONSTRUCTOR, .parent = 0, .phase = BF_EXECUTE,
         .contract = number(13), .class_hash = number(5)}
    };
    SnosExecution tx = {.receipt = {.status = BF_INCLUDED, .calls = calls, .ncalls = 2}};
    SnosRead reads[] = {
        {.space = BF_CLASS_HASH, .address = number(13)},
        {.space = BF_CLASS_HASH, .address = number(13)}
    };
    SnosCapture view = {.writes = rows, .nwrites = sizeof rows / sizeof *rows,
                        .transactions = &tx, .count = 1, .os_reads = reads, .nos = 1};
    CHECK(!snos_host_check_diff(&s, &view));
    calls[1].class_hash = number(9); /* deploy + replace in one block */
    CHECK(!snos_host_check_diff(&s, &view));
    calls[1].contract = number(14);
    CHECK(snos_host_check_diff(&s, &view));
    calls[1].contract = number(13);
    tx.receipt.ncalls = 3;
    CHECK(snos_host_check_diff(&s, &view));
    tx.receipt.ncalls = 1;
    CHECK(snos_host_check_diff(&s, &view));
    tx.receipt.ncalls = 2;
    tx.receipt.status = BF_REVERTED;
    CHECK(snos_host_check_diff(&s, &view));
    tx.receipt.status = BF_INCLUDED;
    calls[0].failed = 1;
    CHECK(snos_host_check_diff(&s, &view));
    calls[0].failed = 0;
    view.nos = 0;
    CHECK(snos_host_check_diff(&s, &view));
    view.nos = 2;
    CHECK(snos_host_check_diff(&s, &view));
    view.nos = 1;
    reads[0].value = number(8);
    CHECK(snos_host_check_diff(&s, &view));
    reads[0].value = number(0);
    CHECK(!snos_host_check_diff(&s, &view));
    for (size_t i = 0; i < view.nwrites; ++i) {
        rows[i].after.limb[2] ^= 1;
        CHECK(snos_host_check_diff(&s, &view));
        rows[i].after.limb[2] ^= 1;
    }
    rows[4].before = number(3);
    CHECK(snos_host_check_diff(&s, &view));
    rows[4].before = number(0);
    view.nwrites--;
    CHECK(snos_host_check_diff(&s, &view));
    view.nwrites++;
    CHECK(!snos_host_check_diff(&s, &view));
    json_object *groups = json_object_object_get(s.state_diff, "storage_diffs");
    json_object_array_add(groups, json_object_get(json_object_array_get_idx(groups, 0)));
    CHECK(snos_host_check_diff(&s, &view));
    json_object_put(s.state_diff);
}

/* Invoke the real Play CASM. Deploy another Play from zero with a
 * constructor writing slot 3, then repeat with a paid panic after Deploy.
 * The failed transaction still reads the target but commits neither write. */
static void test_invoke_deploy(World *w, void *arena)
{
    Args args;
    BfInput input;
    prepare(w, &input, &args, 1, SINGLE);
    const unsigned long script[] = {7, PLAY, 5, 1, 3, 2, 3, 8, 0, 55};
    for (size_t i = 0; i < sizeof script / sizeof *script; ++i) args[5+i] = number(script[i]);
    Felt at, zero = number(0), slot = number(3), value = number(8);
    CHECK(bf_contract_address(&at, &zero, args+7, args+6, args+9, 4));
    for (int panic = 0; panic <= 1; ++panic) {
        size_t n = panic ? 15 : 13;
        input.tx.calldata_len = n;
        args[3] = number(n - 4);
        args[4] = number(n - 5);
        Trace trace = {0};
        BfSummary summary;
        CHECK(run(w, &input, 1, 1, &trace, NULL, &summary) == BF_INCLUDED);
        CHECK(expected[0].status == (panic ? BF_REVERTED : BF_INCLUDED));
        SnosHostRequest r = {
            .version = "0.14.4", .block = &w->block, .old_hash = &w->old_hash,
            .config = &w->config, .read = parent, .resolve = resolve, .context = w,
            .inputs = &input, .expected = expected, .count = 1, .workers = 2, .keep_witness = 1
        };
        SnosCapture out;
        CHECK(snos_host_run(w->session, &r, arena, CAP, &out, NULL) == SNOS_HOST_OK);
        int hashes = 0, slots = 0, reads = 0, constructors = 0;
        for (size_t i = 0; i < out.nos; ++i) {
            const SnosRead *v = out.os_reads + i;
            if (!same(&v->address, &at)) continue;
            CHECK(same(&v->value, &zero));
            if (v->space == BF_CLASS_HASH) ++reads;
        }
        for (size_t i = 0; i < out.nwrites; ++i) {
            const SnosWrite *v = out.writes + i;
            if (!same(&v->address, &at)) continue;
            CHECK(same(&v->before, &zero));
            if (v->space == BF_CLASS_HASH && same(&v->after, args+6)) ++hashes;
            else if (v->space == BF_STORAGE && same(&v->key, &slot) &&
                     same(&v->after, &value)) ++slots;
            else CHECK(0);
        }
        const BfReceipt *receipt = &out.transactions[0].receipt;
        CHECK(out.witnesses && out.witnesses->ncalls == receipt->ncalls);
        const BfWitness *data = out.witnesses;
        for (size_t j = 0; j < data->naccesses; ++j) {
            const CvmAccess *a = data->accesses+j;
            CHECK(a->call < receipt->ncalls);
            if (panic && receipt->calls[a->call].phase == BF_EXECUTE)
                CHECK(a->undone && !a->apply);
        }
        for (size_t i = 0; i < receipt->ncalls; ++i) {
            const BfCall *c = receipt->calls + i;
            if (c->kind != CVM_CONSTRUCTOR) continue;
            CHECK(data->calldata[i].count == 4 &&
                  !memcmp(data->calldata[i].args,args+9,4*sizeof(Felt)));
            CHECK(c->parent < i && same(&c->contract, &at) && same(&c->class_hash, args+6));
            ++constructors;
        }
        CHECK(reads == 1 && slots == !panic && hashes == !panic);
        CHECK(panic || constructors == 1);
        free(trace.bytes);
    }
    puts("Checked nested INVOKE deployment, constructor storage and rollback");
}

int main(void)
{
    World w;
    BfInput inputs[N];
    Args args[N];
    BfSummary summary;
    Trace reference = {0}, actual = {0};
    SnosCapture out;
    SnosHostError err;
    void *arena = malloc(CAP);

    CHECK(arena);
    test_decode(arena);
    test_diff();
    setup(&w);
    w.session = bf_session_create(w.engine);
    CHECK(arena && w.session);
    w.host.receipt = record;
    test_invoke_deploy(&w, arena);
    w.trace = &reference;
    prepare(&w, inputs, args, N, SHARED);
    CHECK(bf_session_run_capture(w.session, &w.host, &w.block, &w.old_hash,
          &w.config, inputs, N, 1, NULL, revert, capture, &summary) == BF_INCLUDED);
    CHECK(reference.reverted == 2);
    SnosHostRequest r = {
        .version = "0.14.4", .block = &w.block, .old_hash = &w.old_hash,
        .config = &w.config, .read = parent, .resolve = resolve, .context = &w,
        .inputs = inputs, .expected = expected, .count = N, .workers = 4, .keep_raw_reads = 1
    };
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_OK);
    CHECK(!out.witnesses);
    size_t exact = out.bytes;
    CHECK(exact && exact < CAP);
    CHECK(snos_host_run(w.session, &r, arena, exact - 1, &out, &err) == SNOS_HOST_SPACE);
    CHECK(err.index == N);
    check_empty(&out);
    CHECK(snos_host_run(w.session, &r, arena, 0, &out, NULL) == SNOS_HOST_SPACE);
    check_empty(&out);

    SnosExpected saved = expected[4];
    expected[4].hash.limb[2] ^= 1;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, &err) == SNOS_HOST_RECEIPT);
    CHECK(err.index == 4);
    check_empty(&out);
    expected[4] = saved;
    expected[4].fee.limb[0] ^= 1;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_RECEIPT);
    check_empty(&out);
    expected[4] = saved;
    expected[4].status = BF_INCLUDED;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_RECEIPT);
    check_empty(&out);
    expected[4] = saved;
    w.bad_slot = 155;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, &err) == SNOS_HOST_EXECUTION);
    CHECK(err.execution == BF_LOCAL);
    check_empty(&out);
    w.bad_slot = 0;
    r.version = "0.14.3";
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_VERSION);
    check_empty(&out);
    r.version = "0.14.4";
    r.count = 0;
    r.keep_raw_reads = 0;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_OK);
    CHECK(!out.transactions && !out.nraw && !out.raw_reads && out.nos && out.nwrites);

    r.count = N;
    r.keep_raw_reads = 1;
    CHECK(snos_host_run(w.session, &r, arena, exact, &out, NULL) == SNOS_HOST_OK);
    r.keep_witness = 1;
    CHECK(snos_host_run(w.session,&r,arena,exact,&out,NULL) == SNOS_HOST_SPACE);
    check_empty(&out);
    CHECK(snos_host_run(w.session,&r,arena,CAP,&out,NULL) == SNOS_HOST_OK);
    CHECK(out.witnesses && out.bytes > exact);
    /* No transient VM pointers, input references or session lifetime. */
    bf_session_destroy(w.session);
    cvm_class_destroy(w.play);
    cvm_class_destroy(w.account);
    cvm_engine_destroy(w.engine);
    memset(inputs, 0, sizeof inputs);
    memset(args, 0, sizeof args);
    size_t words = 0, accesses = 0;
    for (size_t i = 0; i < N; ++i) {
        const BfWitness *data = out.witnesses+i;
        CHECK(data->ncalls == out.transactions[i].receipt.ncalls);
        for (size_t j = 0; j < data->ncalls; ++j) {
            const BfCalldata *input = data->calldata+j;
            for (size_t k = 0; k < input->count; ++k)
                words += input->args[k].limb[0] != 0;
        }
        for (size_t j = 0; j < data->naccesses; ++j)
            accesses += data->accesses[j].call < data->ncalls;
    }
    CHECK(words && accesses);
    encode(&w, &out, &actual);
    CHECK(!memcmp(&out.summary, &summary, sizeof summary));
    CHECK(reference.len == actual.len && !memcmp(reference.bytes, actual.bytes, actual.len));
    printf("SNOS host matched %zu serial bytes, %zu transactions, %zu reverts, "
           "%zu OS reads, %zu writes, %zu arena bytes\n", actual.len, actual.receipts,
           actual.reverted, out.nos, out.nwrites, out.bytes);
    free(reference.bytes);
    free(actual.bytes);
    free(arena);
    return 0;
}
