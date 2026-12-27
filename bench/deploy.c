/* A worker call making one Deploy and invoking the child's constructor. */
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include "contract.h"

#ifdef NDEBUG
#error This driver requires assertions
#endif

static double now(void)
{
    struct timespec t;
    assert(clock_gettime(CLOCK_MONOTONIC,&t) == 0);
    return (double)t.tv_sec*1e9 + t.tv_nsec;
}

int main(int argc, char **argv)
{
    static Script s, child;
    World w;
    Felt expected;
    CvmDeploy d;
    size_t r, i, n;
    double start, ns;
    char address[FELT_HEX_SIZE];

    if (argc != 2) return 1;
    if (!strcmp(argv[1],"0")) n = 0;
    else if (!strcmp(argv[1],"3")) n = 3;
    else if (!strcmp(argv[1],"16")) n = 16;
    else return 1;
    entry(&s,CVM_EXTERNAL,num(1));
    ask(&s,"Deploy");
    word(&s,101); word(&s,201); args(&s,0,n); word(&s,0);
    r = answer(&s,7,3);
    leave(&s,0,SYSTEM,r+2,r+3);
    entry(&child,CVM_CONSTRUCTOR,
          hex("0x28ffe4ff0f226a9107253e17a904099aa4f63a02a5621de0576e5aa71bc5194"));
    leave(&child,0,ARGS,0,0);

    /* Use the same host fixture, but give both engines the Pedersen table. */
    open_world(&w,NULL);
    close_world(&w);
    assert(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&w.engine));
    assert(!cvm_worker_create(w.engine,NULL,&w.worker));
    place(&w,0,&s);
    place(&w,1,&child);
    w.pool[2] = hex("0x800000000000011000000000000000000000000000000000000000000000000");
    d.deployer = num(1);
    d.class_hash = num(101);
    d.salt = num(201);
    d.args = w.pool;
    d.count = n;
    assert(cvm_deploy_address(NULL,&d,&expected) == CVM_HOST_OK);
    w.host.deploy_address = cvm_deploy_address;
    assert(run(&w,0,num(1)) == CVM_RETURNED);
    start = now();
    for (i = 0; i < 30; ++i) {
        assert(run(&w,0,num(1)) == CVM_RETURNED);
        assert(w.r.result_count == 1 && same(w.r.result,expected));
        assert(w.r.calls == 2 && same(&cvm_call_at(w.worker,1)->contract,expected));
        assert(w.r.gas_used == 20000+137120+n*4850);
        assert(w.r.access_count == 1 && w.r.accesses[0].apply &&
               same(&w.r.accesses[0].contract,expected));
    }
    ns = (now()-start)/30;
    felt_hex(address,&expected);
    printf("deploy-%lu %.1f %s\n",(unsigned long)n,ns,address);
    close_world(&w);
    return 0;
}
