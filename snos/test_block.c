/* Link the public API exactly as a node would and exercise refusal paths. */
#include "snos.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *prepare(void *ctx, const SnosInput *s, const SnosDecoded *d,
                           const SnosCapture *c, SnosPlan *p, SnosHints *h)
{
    (void)p; (void)h;
    assert(!s->count && d->request.count == 0);
    assert(c->nos == 6 && c->nwrites == 1);
    assert(!memcmp(&c->writes[0].after,&s->historical_hash,sizeof(Felt)));
    ++*(int *)ctx;
    return "stop before OS";
}

static const char *finish(void *ctx, const SnosRun *r)
{
    (void)ctx; (void)r;
    return "unexpected finish";
}

int main(int argc, char **argv)
{
    SnosInput s = {0};
    SnosReport stats;
    SnosRun *run = NULL;
    int called = 0;
    SnosProvider provider = {&called,prepare,finish};
    SnosWorkspace w = {malloc(4096),malloc(4096),4096,4096};
    assert(w.capture && w.decode);
    assert(snos_block(&s,&w,NULL,&provider,&run,&stats) && !run);
    assert(snos_input_parse(&s,17,NULL,"[]",2));
    assert(snos_block(&s,&w,NULL,NULL,&run,NULL) && !run);
    assert(!called);
    if (argc == 2) {
        FILE *f = fopen(argv[1],"rb");
        char *buf = malloc(1U<<20);
        assert(f && buf);
        size_t n = fread(buf,1,1U<<20,f);
        assert(n > 0 && feof(f) && !ferror(f));
        fclose(f);
        const Felt pin = {{4}};
        assert(!snos_input_parse(&s,17,&pin,buf,n));
        free(buf);
        const char *err = snos_block(&s,&w,NULL,&provider,&run,&stats);
        assert(err && !strcmp(err,"stop before OS") && !run && called == 1);
        assert(stats.decoded_bytes && stats.capture_bytes);
        Felt address = {{1}}, keys[] = {{{6}},{{7}}}, value;
        SnosAccount *a = snos_account_open(s.before,&s.old_root,&s.parent_hash,
                                            &address,keys,2,NULL);
        assert(a);
        SnosAccount *both[] = {a,a};
        assert(!snos_parent_create(&s,both,2));
        SnosParent *parent = snos_parent_create(&s,both,1);
        assert(parent);
        for (int i = 0; i < 3; ++i) {
            assert(snos_parent_read(parent,BF_STORAGE,&address,keys,&value) && value.limb[0]==11);
            assert(snos_parent_read(parent,BF_STORAGE,&address,keys+1,&value) && !value.limb[0]);
            assert(snos_parent_read(parent,BF_NONCE,&address,NULL,&value) && !value.limb[0]);
            assert(!snos_parent_read(parent,BF_STORAGE,&address,&address,&value));
            assert(!snos_parent_read(parent,BF_COMPILED_HASH,&address,NULL,&value));
        }
        SnosWrite write = {.address=address,.space=BF_STORAGE,.key=keys[1],.after=s.historical_hash};
        SnosCapture capture = {.writes=&write,.nwrites=1};
        assert(!snos_parent_check(parent,&s,&capture));
        write.after.limb[0] ^= 1;
        assert(snos_parent_check(parent,&s,&capture));
        write.space = BF_DECLARED;
        assert(snos_parent_check(parent,&s,&capture));
        snos_parent_free(parent);
        s.old_root.limb[0] ^= 1;
        assert(!snos_parent_create(&s,both,1));
        s.old_root.limb[0] ^= 1;
        snos_account_free(a);
        s.alias_counter.limb[0] ^= 1;
        err = snos_block(&s,&w,NULL,&provider,&run,&stats);
        assert(err && !run && called == 1 && !stats.capture_bytes);
        puts("Verified capture precedes OS callback, malformed opening never reaches it");
    }
    snos_input_close(&s);
    free(w.capture);
    free(w.decode);
    return 0;
}
