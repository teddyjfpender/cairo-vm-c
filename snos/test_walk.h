/* Independent consumer of the OS facts. Rehash every digest and walk
 * 251 individual key bits, including paths proving nonmembership. */
#include "poseidon.h"
static size_t visited_nodes;
static Felt walk(const SnosParent *contracts, const SnosAccount *storage,
                 const SnosClassIndex *classes, Felt hash, Felt key,
                 const CvmPedersenTable *table)
{
    unsigned height = 251;
    const Felt zero = {{0}};
    while (height && memcmp(&hash,&zero,sizeof hash)) {
        SnosPreimage p;
        ++visited_nodes;
        if (classes) REQUIRE(snos_class_preimage(classes,&hash,&p));
        else if (storage) REQUIRE(snos_storage_preimage(storage,&hash,&p));
        else REQUIRE(snos_parent_preimage(contracts,&hash,&p));
        REQUIRE(p.kind == SNOS_PATRICIA_BINARY || p.kind == SNOS_PATRICIA_EDGE);
        int edge = p.kind == SNOS_PATRICIA_EDGE;
        Felt inputs[3] = {edge ? p.edge.child : p.binary.left,
                          edge ? p.edge.path : p.binary.right,{{2}}};
        Felt digest;
        if (classes) {
            REQUIRE(cvm_poseidon(inputs,inputs));
            digest = inputs[0];
        } else REQUIRE(cvm_pedersen_fast(&digest,inputs,table));
        if (edge) felt_add(&digest,&digest,&(Felt){{p.edge.length}});
        REQUIRE(!memcmp(&digest,&hash,sizeof hash));
        if (edge) {
            REQUIRE(p.edge.length && p.edge.length <= height);
            for (unsigned j = p.edge.length; j > 0;) {
                --height;
                --j;
                if (((key.limb[height/64] >> (height%64)) ^
                     (p.edge.path.limb[j/64] >> (j%64))) & 1UL) return zero;
            }
            hash = p.edge.child;
        } else {
            --height;
            hash = (key.limb[height/64] >> (height%64)) & 1UL ? p.binary.right : p.binary.left;
        }
    }
    return hash;
}
