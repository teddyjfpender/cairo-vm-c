/* Link the public API exactly as a node would and exercise refusal paths. */
#include "snos.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static const char *prepare(void *ctx, const SnosInput *s, const SnosDecoded *d,
                           const SnosCapture *c, SnosPlan *p, SnosHints *h)
{
    (void)s; (void)d; (void)c; (void)p; (void)h;
    ++*(int *)ctx;
    return "unexpected preparation";
}

static const char *finish(void *ctx, const SnosRun *r)
{
    (void)ctx; (void)r;
    return "unexpected finish";
}

int main(void)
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
    snos_input_close(&s);
    free(w.capture);
    free(w.decode);
    return 0;
}
