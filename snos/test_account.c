/* Exercise account openings over a live nonempty parent. */
#include "account.h"
#include <json-c/json.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>

static void transition(const SnosInput *s, const CvmPedersenTable *table)
{
    SnosDelta *d = NULL;
    const char *err = snos_delta_fetch(s,table,&d);
    if (err) fprintf(stderr,"%s\n",err);
    assert(!err && d && d->count == 10 && d->writes == 26);
    assert(d->deletions == 1 && d->embedded == 1 && d->requests == 10 && d->batches == 2);
    Felt root;
    assert(snos_parent_root(d->parent,d->changes,d->writes,table,&root));
    assert(!memcmp(&root,&s->new_root,sizeof root));
    printf("Derived root at %u from %zu accounts and %zu writes including %zu deletion\n",
           s->height,d->count,d->writes,d->deletions);
    SnosChange changed[26];
    memcpy(changed,d->changes,sizeof changed);
    for (size_t i = 0; i < 13; ++i) {
        SnosChange tmp = changed[i];
        changed[i] = changed[25-i];
        changed[25-i] = tmp;
    }
    assert(snos_parent_root(d->parent,changed,d->writes,table,&root));
    assert(!memcmp(&root,&s->new_root,sizeof root));
    memcpy(changed,d->changes,sizeof changed);
    changed[0].before.limb[0] ^= 1;
    assert(!snos_parent_root(d->parent,changed,d->writes,table,&root));
    changed[0].before.limb[0] ^= 1;
    changed[0].after.limb[0] ^= 1;
    assert(!snos_parent_root(d->parent,changed,d->writes,table,&root) ||
           memcmp(&root,&s->new_root,sizeof root));
    snos_delta_free(d);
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
    SnosDelta *missing = NULL;
    assert(snos_delta_embedded(&input,NULL,&missing) && !missing);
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
