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
