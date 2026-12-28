/* Exercise account openings over a live nonempty parent. */
#include "account.h"
#include <json-c/json.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>

typedef struct json_object Json;
static Json *member(Json *j, const char *name)
{
    Json *out = json_object_object_get(j,name);
    assert(out);
    return out;
}
static Felt field(Json *j, const char *name)
{
    Felt value;
    assert(felt_parse(&value,json_object_get_string(member(j,name))));
    return value;
}
static int compare(Felt a, Felt b)
{
    for (int i = 3; i >= 0; --i)
        if (a.limb[i] != b.limb[i]) return a.limb[i] < b.limb[i] ? -1 : 1;
    return 0;
}
static int order(const void *a, const void *b)
{
    const SnosChange *x = a, *y = b;
    int diff = compare(x->address,y->address);
    if (diff) return diff;
    if (x->nonce != y->nonce) return x->nonce-y->nonce;
    return compare(x->key,y->key);
}

/* The delta comes from RPC, not Blockifier. This test authenticates the
 * parent and derives the child with no openings from the child. */
static void transition(const SnosInput *s, const CvmPedersenTable *table)
{
    Json *groups = member(s->state_diff,"storage_diffs");
    Json *nonces = member(s->state_diff,"nonces");
    SnosAccount *accounts[128];
    SnosChange changes[1024] = {0};
    size_t n = 0, count = 0;
    for (size_t i = 0; i < json_object_array_length(groups); ++i) {
        Json *g = json_object_array_get_idx(groups,i);
        Felt address = field(g,"address");
        Json *entries = member(g,"storage_entries");
        for (size_t j = 0; j < json_object_array_length(entries); ++j) {
            Json *e = json_object_array_get_idx(entries,j);
            assert(n < 1024);
            changes[n++] = (SnosChange){.address=address,.key=field(e,"key"),.after=field(e,"value")};
        }
    }
    size_t storage = n;
    for (size_t i = 0; i < json_object_array_length(nonces); ++i) {
        Json *nonce = json_object_array_get_idx(nonces,i);
        assert(n < 1024);
        changes[n++] = (SnosChange){.address=field(nonce,"contract_address"),
                                    .after=field(nonce,"nonce"),.nonce=1};
    }
    fprintf(stderr,"state update: %zu storage, %zu nonces, %zu deployments, %zu declarations\n",
            storage,n-storage,json_object_array_length(member(s->state_diff,"deployed_contracts")),
            json_object_array_length(member(s->state_diff,"declared_classes")));
    qsort(changes,n,sizeof *changes,order);
    for (size_t i = 0; i < n;) {
        Felt keys[SNOS_MAX_KEYS] = {0};
        size_t end = i, len = 0;
        while (end < n && !compare(changes[end].address,changes[i].address)) {
            if (!changes[end].nonce) {
                assert(len < SNOS_MAX_KEYS);
                keys[len++] = changes[end].key;
            }
            ++end;
        }
        assert(count < 128);
        SnosAccount *opened;
        const char *err = snos_account_fetch(s,&changes[i].address,keys,len ? len : 1,table,&opened);
        if (err) fprintf(stderr,"account %zu, %zu keys: %s\n",count,len,err);
        assert(!err && opened);
        Felt deleted[SNOS_MAX_KEYS], zero = {{0}};
        size_t removed = 0;
        for (size_t j = i; j < end; ++j)
            if (!changes[j].nonce && !compare(changes[j].after,zero))
                deleted[removed++] = changes[j].key;
        if (removed) {
            size_t extra = snos_deletion_keys(opened,deleted,removed,keys);
            fprintf(stderr,"account %zu, %zu deletes, paths %zu -> %zu\n",count,removed,len,extra);
            assert(extra >= len);
            if (extra > len) {
                snos_account_free(opened);
                err = snos_account_fetch(s,&changes[i].address,keys,extra,table,&opened);
                assert(!err && opened);
            }
        }
        accounts[count++] = opened;
        for (size_t j = i; j < end; ++j) {
            SnosChange *c = changes+j;
            if (c->nonce) c->before = snos_leaf(opened)->nonce;
            else assert(snos_storage(opened,&c->key,&c->before));
        }
        for (size_t j = i; j < end; ++j) assert(compare(changes[j].before,changes[j].after));
        SnosParent *one = snos_parent_create(s,&opened,1);
        Felt trial;
        if (!one || !snos_parent_root(one,changes+i,end-i,table,&trial)) {
            fprintf(stderr,"cannot derive subroot for account %zu at row %zu with %zu keys\n",count-1,i,len);
            abort();
        }
        snos_parent_free(one);
        i = end;
    }
    SnosParent *parent = snos_parent_create(s,accounts,count);
    Felt root;
    assert(parent && snos_parent_root(parent,changes,n,table,&root));
    assert(!compare(root,s->new_root));
    printf("Derived child state root at %u from %zu accounts and %zu writes\n",s->height,count,n);
    changes[0].before.limb[0] ^= 1;
    assert(!snos_parent_root(parent,changes,n,table,&root));
    changes[0].before.limb[0] ^= 1;
    changes[0].after.limb[0] ^= 1;
    assert(!snos_parent_root(parent,changes,n,table,&root) || compare(root,s->new_root));
    snos_parent_free(parent);
    for (size_t i = 0; i < count; ++i) snos_account_free(accounts[i]);
}

int main(void)
{
    assert(!curl_global_init(CURL_GLOBAL_DEFAULT));
    char *data = NULL;
    size_t len = 0;
    SnosInput input = {0};
    Felt pin;
    assert(felt_parse(&pin,"0x2a23315e5583a61e3dff250f59c897f89e31984a2313f5a37cbffe60c1cd4f2"));
    assert(!snos_input_fetch(20061000,&data,&len));
    assert(!snos_input_parse(&input,20061000,&pin,data,len));
    free(data);
    assert(input.count == 4);
    CvmPedersenTable *table = cvm_pedersen_table_new();
    assert(table);
    SnosAccount *a = NULL;
    const Felt address = {{1}}, keys[] = {{{20060988}},{{20060989}},{{20060990}}};
    const char *err = snos_account_fetch(&input,&address,keys,3,table,&a);
    if (err) fprintf(stderr,"%s\n",err);
    assert(!err && a);
    Felt out, zero = {{0}};
    for (int i = 0; i < 3; ++i) {
        assert(snos_storage(a,keys+i,&out));
        assert((!memcmp(&out,&zero,sizeof out)) == (i == 2));
    }
    assert(!snos_storage(a,&zero,&out));
    snos_account_free(a);
    puts("Verified two occupied keys and one absence at 20060999 in one proof");
    Felt strk, slots[] = {{{0}},{{1}},{{2}}};
    assert(felt_parse(&strk,"0x04718f5a0fc34cc1af16a1cdee98ffb20c31f5cd61d6ab07201858f4287c938d"));
    err = snos_account_fetch(&input,&strk,slots,3,table,&a);
    if (err) fprintf(stderr,"%s\n",err);
    assert(!err && a && memcmp(&snos_leaf(a)->class_hash,&zero,sizeof zero));
    for (int i = 0; i < 3; ++i) assert(snos_storage(a,slots+i,&out));
    puts("Authenticated STRK class hash, nonce and three storage openings");
    snos_account_free(a);
    transition(&input,table);
    cvm_pedersen_table_free(table);
    snos_input_close(&input);
    curl_global_cleanup();
    return 0;
}
